/* How a numbered semantic index is read: by place, by node and label, in order from a place, and
 * what changed in it since another. */
#include "semantic_numbers.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

size_t litryn_semantic_count(const litryn_semantic_index *x)
{
    if (!x || !x->numbers || !x->numbers->pieces)
    {
        return 0;
    }
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(x->numbers->pieces, totals);
    return totals[COUNT_ENTRIES];
}

const litryn_semantic_entry *litryn_semantic_at(const litryn_semantic_index *x, size_t i)
{
    if (i >= litryn_semantic_count(x))
    {
        return NULL;
    }
    const litryn_driver_sequence *pieces = x->numbers->pieces;
    const size_t at = litryn_driver_sequence_find(pieces, COUNT_ENTRIES, i);
    bases before;
    (void)litryn_driver_sequence_bases(pieces, at, before);
    litryn_driver_reader reader = {0};
    return piece_at(pieces, &reader, at)->entries + (i - before[COUNT_ENTRIES]);
}

/* What a lookup among the pieces under one key looks for, and where it found it. */
typedef struct search
{
    litryn_authored_handle node;
    litryn_semantic_made made;
    const char *label;
    const litryn_semantic_entry *entry; /* The very one (litryn_semantic_placed). */
    placed_entry found;
} search;

static bool find_in(void *user, size_t i, const void *record)
{
    search *s = user;
    const piece *p = record;
    s->found = (placed_entry){.piece = i, .k = p->entry_count, .of = p};
    if (s->entry)
    {
        s->found.k = s->entry >= p->entries && s->entry < p->entries + p->entry_count
                         ? (size_t)(s->entry - p->entries)
                         : p->entry_count;
        return s->found.k < p->entry_count;
    }
    if (!s->label)
    {
        size_t low = 0;
        size_t high = p->entry_count;
        while (low < high)
        {
            const size_t mid = low + (high - low) / 2;
            const litryn_semantic_entry *e = p->entries + p->by_node[mid];
            const bool before = name_before(e->node, &e->made, s->node, &s->made);
            low = before ? mid + 1 : low;
            high = before ? high : mid;
        }
        const litryn_semantic_entry *e = low < p->entry_count ? p->entries + p->by_node[low] : NULL;
        s->found.k = e && !name_before(s->node, &s->made, e->node, &e->made) ? p->by_node[low]
                                                                             : p->entry_count;
        return s->found.k < p->entry_count;
    }
    size_t k = 0;
    for (; k < p->entry_count && !same_name(p->entries[k].label, s->label); ++k)
    {
    }
    s->found.k = k;
    return k < p->entry_count;
}

static bool find(const litryn_semantic_numbers *n, litryn_u64 key, search *s)
{
    return n && litryn_driver_sequence_lookup(n->pieces, key, 0, find_in, s) != SIZE_MAX;
}

/* Whether what `s` looks for is in the piece found last or one of the few on either side: one after
 * another is asked for in the order of the text or against it. */
static bool find_beside(const litryn_semantic_numbers *n, litryn_semantic_near *near, search *s)
{
    const size_t beside = 4;
    const size_t count = near ? litryn_driver_sequence_count(n->pieces) : 0;
    for (size_t step = 0; near && step <= 2 * beside; ++step)
    {
        const size_t far = (step + 1) / 2;
        const size_t i = step % 2 ? near->piece - far : near->piece + far;
        const piece *p = i < count ? piece_at(n->pieces, &near->reader, i) : NULL;
        /* One of what a call shows may hold a node twice: then the first is its. */
        if (p && (s->entry || (p->from.facts && !p->from.facts->written)) && find_in(s, i, p))
        {
            return true;
        }
    }
    return false;
}

static const litryn_semantic_entry *entry_of(bool found, const search *s)
{
    return found ? s->found.of->entries + s->found.k : NULL;
}

bool litryn_semantic_placed(const litryn_semantic_numbers *n, litryn_semantic_near *near,
                            const litryn_semantic_entry *e, placed_entry *out)
{
    search s = {.entry = e, .node = litryn_authored_handle_null()};
    const bool found = find_beside(n, near, &s) ||
                       find(n, e->generated ? made_key(e->made.call) : node_key(e->node), &s);
    *out = s.found;
    if (near && found)
    {
        near->piece = s.found.piece;
    }
    return found;
}

size_t litryn_semantic_place(const litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    placed_entry at;
    if (!litryn_semantic_placed(x->numbers, NULL, e, &at))
    {
        return SIZE_MAX;
    }
    bases before;
    (void)litryn_driver_sequence_bases(x->numbers->pieces, at.piece, before);
    return before[COUNT_ENTRIES] + at.k;
}

static search generated(litryn_semantic_made made)
{
    return (search){.node = litryn_authored_handle_null(), .made = made};
}

bool litryn_semantic_find_placed(const litryn_semantic_numbers *n, litryn_semantic_near *near,
                                 litryn_u64 element, placed_entry *out)
{
    litryn_u32 place;
    const litryn_authored_handle in = litryn_semantic_element_node(element, &place);
    if (!litryn_authored_handle_is_valid(in) || !n)
    {
        return false;
    }
    search s = place ? generated((litryn_semantic_made){.call = in, .place = place})
                     : (search){.node = in};
    const bool found = find_beside(n, near, &s) || find(n, place ? made_key(in) : node_key(in), &s);
    *out = s.found;
    if (near && found)
    {
        near->piece = s.found.piece;
    }
    return found;
}

const litryn_semantic_entry *litryn_semantic_find_generated(const litryn_semantic_index *x,
                                                            litryn_semantic_made made)
{
    search s = generated(made);
    return entry_of(litryn_authored_handle_is_valid(made.call) &&
                        find(x->numbers, made_key(made.call), &s),
                    &s);
}

const litryn_semantic_entry *litryn_semantic_find_node(const litryn_semantic_index *x,
                                                       litryn_authored_handle node)
{
    search s = {.node = node};
    return entry_of(litryn_authored_handle_is_valid(node) && find(x->numbers, node_key(node), &s),
                    &s);
}

const litryn_semantic_entry *litryn_semantic_find_near(const litryn_semantic_index *x,
                                                       litryn_semantic_near *near,
                                                       litryn_u64 element)
{
    placed_entry at;
    return litryn_semantic_find_placed(x->numbers, near, element, &at) ? at.of->entries + at.k
                                                                       : NULL;
}

const litryn_semantic_entry *litryn_semantic_find_element(const litryn_semantic_index *x,
                                                          litryn_u64 element)
{
    return litryn_semantic_find_near(x, NULL, element);
}

const litryn_semantic_entry *litryn_semantic_find_label(const litryn_semantic_index *x,
                                                        const char *label)
{
    search s = {.node = litryn_authored_handle_null(), .label = label};
    return entry_of(named(label) && find(x->numbers, label_key(label), &s), &s);
}

litryn_u64 litryn_semantic_id_key(const char *id)
{
    return label_key(id);
}

/* What the ids of one key name, being gathered (litryn_semantic_find_key). */
typedef struct gathering
{
    litryn_u64 key;
    litryn_vector *out;
    size_t from; /* The first of them in `out`. */
    litryn_result status;
} gathering;

static bool gather(void *user, size_t i, const void *record)
{
    (void)i;
    gathering *g = user;
    const piece *p = record;
    for (size_t k = 0; g->status == LITRYN_OK && k < p->entry_count; ++k)
    {
        const litryn_semantic_entry *e = p->entries + k;
        bool first = named(e->label) && label_key(e->label) == g->key;
        const litryn_semantic_entry *const *met = g->out->data;
        for (size_t m = g->from; first && m < g->out->length; ++m)
        {
            first = !same_name(met[m]->label, e->label);
        }
        g->status = first ? litryn_vector_append(g->out, &e, 1) : LITRYN_OK;
    }
    return g->status != LITRYN_OK;
}

litryn_result litryn_semantic_find_key(const litryn_semantic_index *x, litryn_u64 key,
                                       litryn_vector *out)
{
    gathering g = {.key = key, .out = out, .from = out->length, .status = LITRYN_OK};
    if (x && x->numbers)
    {
        (void)litryn_driver_sequence_lookup(x->numbers->pieces, key, 0, gather, &g);
    }
    return g.status;
}

const litryn_semantic_entry *litryn_semantic_owner(const litryn_semantic_index *x,
                                                   const litryn_semantic_entry *e)
{
    if (e->parent == SIZE_MAX)
    {
        return e->owner ? litryn_semantic_find_element(x, e->owner) : NULL;
    }
    placed_entry at;
    return litryn_semantic_placed(x->numbers, NULL, e, &at) ? at.of->entries + e->parent : NULL;
}

litryn_authored_origin litryn_semantic_written(const litryn_semantic_index *x,
                                               litryn_authored_handle item,
                                               litryn_authored_origin in_item)
{
    if (!litryn_authored_handle_is_valid(item) || !in_item.start)
    {
        return in_item;
    }
    litryn_authored_origin at;
    if (!x->authored || litryn_authored_result_whole(x->authored, item, &at) != LITRYN_OK ||
        !at.length)
    {
        return (litryn_authored_origin){0};
    }
    in_item.start += at.start - 1;
    return in_item;
}

const litryn_semantic_story *litryn_semantic_story_of(const litryn_semantic_index *x, size_t story)
{
    const size_t s = story_place(x ? x->numbers : NULL, story);
    return s < (x ? x->stories.length : 0) ? (const litryn_semantic_story *)x->stories.data + s
                                           : NULL;
}

bool litryn_semantic_story_entries(const litryn_semantic_index *x, size_t story, size_t *first,
                                   size_t *count)
{
    *first = *count = 0;
    const size_t s = story_place(x ? x->numbers : NULL, story);
    size_t at;
    size_t end;
    if (!x || s == SIZE_MAX || !litryn_semantic_story_pieces(x->numbers->pieces, s, &at, &end))
    {
        return false;
    }
    bases before;
    bases after;
    (void)litryn_driver_sequence_bases(x->numbers->pieces, at, before);
    (void)litryn_driver_sequence_bases(x->numbers->pieces, end, after);
    *first = before[COUNT_ENTRIES];
    *count = after[COUNT_ENTRIES] - before[COUNT_ENTRIES];
    return *count > 0;
}

litryn_semantic_cursor litryn_semantic_from(const litryn_semantic_index *x, size_t place,
                                            unsigned kinds)
{
    litryn_semantic_cursor c = {.index = x, .kinds = kinds, .next = place, .piece = SIZE_MAX};
    if (x && x->numbers && place < litryn_semantic_count(x))
    {
        c.piece = litryn_driver_sequence_find(x->numbers->pieces, COUNT_ENTRIES, place);
        bases before;
        (void)litryn_driver_sequence_bases(x->numbers->pieces, c.piece, before);
        c.first = before[COUNT_ENTRIES];
    }
    return c;
}

const litryn_semantic_entry *litryn_semantic_next(litryn_semantic_cursor *c)
{
    const litryn_driver_sequence *pieces = c->piece == SIZE_MAX ? NULL : c->index->numbers->pieces;
    const size_t count = pieces ? litryn_driver_sequence_count(pieces) : 0;
    const litryn_u64 any = c->kinds ? c->kinds : HAS_ENTRIES;
    while (c->piece < count)
    {
        const piece *p = piece_at(pieces, &c->reader, c->piece);
        for (size_t k = c->next - c->first; k < p->entry_count; ++k)
        {
            if (HAS(p->entries[k].kind) & any)
            {
                c->place = c->first + k;
                c->next = c->place + 1;
                return p->entries + k;
            }
        }
        c->piece = litryn_driver_sequence_find_flagged(pieces, c->piece + 1, any);
        if (c->piece < count)
        {
            bases before;
            (void)litryn_driver_sequence_bases(pieces, c->piece, before);
            c->first = c->next = before[COUNT_ENTRIES];
        }
    }
    c->piece = SIZE_MAX;
    return NULL;
}

/* The piece the cursor's next record is in: its own, or the next with a flag of `mask`; NULL past
 * the last. */
static const piece *records_piece(const litryn_semantic_index *x, litryn_semantic_records_cursor *c,
                                  litryn_u64 mask)
{
    const litryn_driver_sequence *pieces = x && x->numbers ? x->numbers->pieces : NULL;
    const size_t at = pieces ? litryn_driver_sequence_find_flagged(pieces, c->piece, mask) : 0;
    if (!pieces || at >= litryn_driver_sequence_count(pieces))
    {
        return NULL;
    }
    c->next = at == c->piece ? c->next : 0;
    c->piece = at;
    return piece_at(pieces, &c->reader, at);
}

/* The cursor's next record in its piece, of `count` there, which it goes past. */
static size_t records_take(litryn_semantic_records_cursor *c, size_t count)
{
    const size_t at = c->next++;
    if (c->next == count)
    {
        ++c->piece;
        c->next = 0;
    }
    return at;
}

const litryn_semantic_reference *litryn_semantic_next_reference(const litryn_semantic_index *x,
                                                                litryn_semantic_records_cursor *c)
{
    const piece *p = records_piece(x, c, HAS_REFERENCE);
    if (!p)
    {
        return NULL;
    }
    return p->references + records_take(c, p->reference_count);
}

bool litryn_semantic_next_empty(const litryn_semantic_index *x, litryn_semantic_records_cursor *c,
                                litryn_authored_origin *out)
{
    const piece *p = records_piece(x, c, HAS_EMPTY);
    if (!p)
    {
        return false;
    }
    *out = litryn_semantic_written(x, litryn_semantic_source_item(&p->from),
                                   p->empty_bodies[records_take(c, p->empty_count)]);
    return true;
}

const litryn_semantic_drawing *litryn_semantic_next_drawing(const litryn_semantic_index *x,
                                                            litryn_semantic_records_cursor *c,
                                                            litryn_authored_origin *call)
{
    const piece *p = records_piece(x, c, HAS_DRAWING);
    if (!p)
    {
        return NULL;
    }
    const litryn_semantic_facts *f = p->from.facts;
    const litryn_semantic_drawing *d = f->drawn + records_take(c, f->drawn_count);
    *call = litryn_semantic_written(x, litryn_semantic_source_item(&p->from), d->in_item);
    return d;
}

const litryn_semantic_stopped *litryn_semantic_next_stopped(const litryn_semantic_index *x,
                                                            litryn_semantic_records_cursor *c,
                                                            size_t *item)
{
    const piece *p = records_piece(x, c, HAS_STOPPED);
    if (!p)
    {
        return NULL;
    }
    bases before;
    (void)litryn_driver_sequence_bases(x->numbers->pieces, c->piece, before);
    *item = before[COUNT_ITEMS];
    return p->from.facts->stopped + records_take(c, p->from.facts->stopped_count);
}

/* How many parts stand before those of story `story`, and how many it has. */
static bool story_items(const litryn_semantic_numbers *n, size_t story, size_t *before,
                        size_t *count)
{
    size_t first = 0;
    size_t end = 0;
    if (!n || !litryn_semantic_story_pieces(n->pieces, story, &first, &end))
    {
        return false;
    }
    bases from;
    bases to;
    (void)litryn_driver_sequence_bases(n->pieces, first, from);
    (void)litryn_driver_sequence_bases(n->pieces, end, to);
    *before = from[COUNT_ITEMS];
    *count = to[COUNT_ITEMS] - from[COUNT_ITEMS];
    return true;
}

size_t litryn_semantic_items_before(const litryn_semantic_index *x, size_t story, size_t part)
{
    size_t before = 0;
    size_t count = 0;
    (void)story_items(x ? x->numbers : NULL, story, &before, &count);
    return before + part;
}

size_t litryn_semantic_numbers_story(const litryn_semantic_numbers *n, size_t place,
                                     litryn_authored_handle body)
{
    const story_row *rows = n->stories.data;
    const size_t count = n->stories.length;
    if (place < count && litryn_authored_handle_equal(rows[place].body, body))
    {
        return place;
    }
    size_t at = 0;
    while (at < count && !litryn_authored_handle_equal(rows[at].body, body))
    {
        ++at;
    }
    return at < count ? at : SIZE_MAX;
}

litryn_result litryn_semantic_numbers_parts(const litryn_semantic_numbers *n, size_t story,
                                            size_t first, size_t end, litryn_vector *parts)
{
    size_t before = 0;
    size_t count = 0;
    if (!story_items(n, story, &before, &count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    end = end < count ? end : count;
    const litryn_driver_sequence *pieces = n->pieces;
    litryn_driver_reader reader = {0};
    size_t i = first < end ? litryn_driver_sequence_find(pieces, COUNT_ITEMS, before + first) : 0;
    for (; first < end; ++i)
    {
        const source *from = &piece_at(pieces, &reader, i)->from;
        if (part_begins(from))
        {
            TRY(litryn_vector_append(parts, &from->facts, 1));
            litryn_semantic_facts_hold(from->facts);
            ++first;
        }
    }
    return LITRYN_OK;
}

/* The parts of one story of an index, walked. */
typedef struct parts_walk
{
    const litryn_driver_sequence *pieces;
    litryn_driver_reader reader;
    size_t at, end; /* Its next piece, and where they end. */
    size_t part;    /* How many parts are before that. */
} parts_walk;

static bool parts_begin(const litryn_semantic_numbers *n, size_t story, parts_walk *k)
{
    *k = (parts_walk){.pieces = n->pieces};
    return story < n->stories.length &&
           litryn_semantic_story_pieces(n->pieces, story, &k->at, &k->end);
}

/* The piece the next part begins with, which the walk is brought to; NULL past the last. */
static const piece *part_next(parts_walk *k)
{
    for (; k->at < k->end; ++k->at)
    {
        const piece *p = piece_at(k->pieces, &k->reader, k->at);
        if (part_begins(&p->from))
        {
            return p;
        }
    }
    return NULL;
}

/* Whether a part of `p`'s name is still to come in `k`. */
static bool part_comes(const parts_walk *k, const piece *p)
{
    const size_t at = litryn_driver_sequence_named(k->pieces, p->from.identity);
    return at != SIZE_MAX && at >= k->at && at < k->end;
}

/* Both walks past the pieces they share. */
static void parts_skip(parts_walk *a, parts_walk *b)
{
    for (size_t shared = 1; shared && a->at < a->end && b->at < b->end;)
    {
        shared = litryn_driver_sequence_together(a->pieces, a->at, b->pieces, b->at);
        shared = shared < a->end - a->at ? shared : a->end - a->at;
        shared = shared < b->end - b->at ? shared : b->end - b->at;
        bases before;
        bases after;
        (void)litryn_driver_sequence_bases(a->pieces, a->at, before);
        (void)litryn_driver_sequence_bases(a->pieces, a->at + shared, after);
        a->at += shared;
        b->at += shared;
        a->part += after[COUNT_ITEMS] - before[COUNT_ITEMS];
        b->part += after[COUNT_ITEMS] - before[COUNT_ITEMS];
    }
}

litryn_result litryn_semantic_numbers_differ(const litryn_semantic_numbers *last, size_t story,
                                             const litryn_semantic_numbers *now, size_t now_story,
                                             litryn_vector *out)
{
    parts_walk a;
    parts_walk b;
    if (!parts_begin(last, story, &a) || !parts_begin(now, now_story, &b))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t had = out->length;
    for (;;)
    {
        parts_skip(&a, &b);
        const piece *x = part_next(&a);
        const piece *y = part_next(&b);
        if (!x && !y)
        {
            return LITRYN_OK;
        }
        const bool both = x && y && x->from.identity == y->from.identity;
        /* One that comes later is not replaced here; of two that both do, the last's is. */
        const bool only_new = !both && y && (!x || (part_comes(&b, x) && !part_comes(&a, y)));
        if (!both || x->from.facts != y->from.facts)
        {
            litryn_semantic_difference *d =
                out->length > had ? (litryn_semantic_difference *)out->data + out->length - 1
                                  : NULL;
            if (!d || d->first + d->was != a.part || d->at + d->made != b.part)
            {
                const litryn_semantic_difference begun = {.first = a.part, .at = b.part};
                TRY(litryn_vector_append(out, &begun, 1));
                d = (litryn_semantic_difference *)out->data + out->length - 1;
            }
            d->was += both || !only_new;
            d->made += both || only_new;
        }
        a.at += both || !only_new;
        a.part += both || !only_new;
        b.at += both || only_new;
        b.part += both || only_new;
    }
}

size_t litryn_semantic_issue_count(const litryn_semantic_index *x)
{
    return x && x->numbers && x->numbers->found ? x->numbers->found->findings.length : 0;
}

/* The piece of an identity, the cursor brought to it: its own or one of the few behind it, or else
 * looked for by its name, which costs more than passing those. */
static const piece *piece_named(const litryn_driver_sequence *pieces,
                                litryn_semantic_records_cursor *c, litryn_u64 identity)
{
    const size_t beside = 4;
    const size_t count = litryn_driver_sequence_count(pieces);
    for (size_t i = c->piece; i < count && i - c->piece <= beside; ++i)
    {
        const piece *p = piece_at(pieces, &c->reader, i);
        if (p->from.identity == identity)
        {
            c->piece = i;
            return p;
        }
    }
    const size_t at = litryn_driver_sequence_named(pieces, identity);
    if (at == SIZE_MAX)
    {
        return NULL;
    }
    c->piece = at;
    return piece_at(pieces, &c->reader, at);
}

litryn_semantic_issue litryn_semantic_issue_at(const litryn_semantic_index *x,
                                               litryn_semantic_records_cursor *c, size_t i)
{
    const finding *f = (const finding *)x->numbers->found->findings.data + i;
    const piece *p = piece_named(x->numbers->pieces, c, f->identity);
    litryn_semantic_issue out = f->issue;
    out.origin = (litryn_authored_origin){0};
    if (p)
    {
        out.origin = litryn_semantic_written(x, litryn_semantic_source_item(&p->from),
                                             f->of == OF_ISSUE   ? p->issues[f->at].origin
                                             : f->of == OF_ENTRY ? p->entries[f->at].in_item
                                                                 : p->references[f->at].in_item);
    }
    return out;
}

/* ---- Changes. ---- */

litryn_result litryn_semantic_changes_init(litryn_semantic_changes *x, litryn_allocator allocator)
{
    *x = (litryn_semantic_changes){0};
    TRY(litryn_vector_init(&x->changed, allocator, sizeof(litryn_u64), _Alignof(litryn_u64)));
    return litryn_vector_init(&x->ids, allocator, sizeof(litryn_u64), _Alignof(litryn_u64));
}

void litryn_semantic_changes_destroy(litryn_semantic_changes *x)
{
    if (x)
    {
        litryn_vector_destroy(&x->changed);
        litryn_vector_destroy(&x->ids);
        *x = (litryn_semantic_changes){0};
    }
}

/* Whether two indexes' problems were found among the same ids of the graph's elements. */
static bool same_elements(const diagnosis *a, const diagnosis *b)
{
    return a == b || (a && b && a->named == b->named && a->names.length == b->names.length &&
                      (!a->names.length || !memcmp(a->names.data, b->names.data, a->names.length)));
}

litryn_result litryn_semantic_changes_state(litryn_semantic_changes *x,
                                            const litryn_semantic_index *index,
                                            const litryn_semantic_numbers *last, litryn_u64 since)
{
    const litryn_semantic_numbers *now = index ? index->numbers : NULL;
    x->stated = false;
    x->listings = 0;
    x->elements = false;
    litryn_vector_clear(&x->changed);
    litryn_vector_clear(&x->ids);
    if (!now || !last || (litryn_driver_sequence_flags(now->pieces) & HAS_OPEN) ||
        (litryn_driver_sequence_flags(last->pieces) & HAS_OPEN) || now->line != last->line ||
        (now->id != last->id && now->base != last->id))
    {
        return LITRYN_OK;
    }
    const bool same = now->id == last->id;
    if (!same && now->changed.length)
    {
        TRY(litryn_vector_append(&x->changed, now->changed.data, now->changed.length));
    }
    if (!same && now->ids.length)
    {
        TRY(litryn_vector_append(&x->ids, now->ids.data, now->ids.length));
    }
    x->listings = same ? 0 : now->listings;
    x->elements = !same_elements(now->found, last->found);
    x->stated = true;
    x->since = since;
    return LITRYN_OK;
}
