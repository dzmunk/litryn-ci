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

/* What a lookup among the pieces under one key looks for, and the entry it found. */
typedef struct search
{
    litryn_authored_handle node;
    size_t story, occurrence;
    const char *label;
    const litryn_semantic_entry *entry; /* The very one, for litryn_semantic_place. */
    const litryn_semantic_entry *found;
} search;

static bool find_in(void *user, size_t i, const void *record)
{
    (void)i;
    search *s = user;
    const piece *p = record;
    if (s->entry)
    {
        s->found =
            s->entry >= p->entries && s->entry < p->entries + p->entry_count ? s->entry : NULL;
        return s->found != NULL;
    }
    if (litryn_authored_handle_is_valid(s->node))
    {
        size_t low = 0;
        size_t high = p->entry_count;
        while (low < high)
        {
            const size_t mid = low + (high - low) / 2;
            const litryn_u32 at = p->entries[p->by_node[mid]].node.index;
            low = at < s->node.index ? mid + 1 : low;
            high = at < s->node.index ? high : mid;
        }
        const litryn_semantic_entry *e = low < p->entry_count ? p->entries + p->by_node[low] : NULL;
        s->found = e && e->node.index == s->node.index && !e->generated ? e : NULL;
        return s->found != NULL;
    }
    for (size_t k = 0; k < p->entry_count; ++k)
    {
        const litryn_semantic_entry *e = p->entries + k;
        if (s->label ? !strcmp(e->label ? e->label : "", s->label)
                     : e->generated && e->story == s->story && e->occurrence == s->occurrence)
        {
            s->found = e;
            return true;
        }
    }
    return false;
}

/* The piece holding the very entry `e`; SIZE_MAX for none. */
static size_t piece_of(const litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    search s = {.entry = e, .node = litryn_authored_handle_null()};
    return litryn_driver_sequence_lookup(x->numbers->pieces,
                                         e->generated ? occurrence_key(e->story, e->occurrence)
                                                      : node_key(e->node),
                                         SIZE_MAX, find_in, &s);
}

size_t litryn_semantic_place(const litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    const size_t at = piece_of(x, e);
    if (at == SIZE_MAX)
    {
        return SIZE_MAX;
    }
    bases before;
    (void)litryn_driver_sequence_bases(x->numbers->pieces, at, before);
    litryn_driver_reader reader = {0};
    return before[COUNT_ENTRIES] + (size_t)(e - piece_at(x->numbers->pieces, &reader, at)->entries);
}

static const litryn_semantic_entry *find(const litryn_semantic_index *x, litryn_u64 key, search s)
{
    if (x->numbers)
    {
        (void)litryn_driver_sequence_lookup(x->numbers->pieces, key, SIZE_MAX, find_in, &s);
    }
    return s.found;
}

const litryn_semantic_entry *litryn_semantic_find_generated(const litryn_semantic_index *x,
                                                            size_t story, size_t occurrence)
{
    return find(
        x, occurrence_key(story, occurrence),
        (search){.node = litryn_authored_handle_null(), .story = story, .occurrence = occurrence});
}

const litryn_semantic_entry *litryn_semantic_find_node(const litryn_semantic_index *x,
                                                       litryn_authored_handle node)
{
    return litryn_authored_handle_is_valid(node) ? find(x, node_key(node), (search){.node = node})
                                                 : NULL;
}

const litryn_semantic_entry *litryn_semantic_find_label(const litryn_semantic_index *x,
                                                        const char *label)
{
    return named(label) ? find(x, label_key(label),
                               (search){.node = litryn_authored_handle_null(), .label = label})
                        : NULL;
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
        (void)litryn_driver_sequence_lookup(x->numbers->pieces, key, SIZE_MAX, gather, &g);
    }
    return g.status;
}

const litryn_semantic_entry *litryn_semantic_owner(const litryn_semantic_index *x,
                                                   const litryn_semantic_entry *e)
{
    const size_t at = e->kind == LITRYN_SEMANTIC_ITEM || e->kind == LITRYN_SEMANTIC_CAPTION
                          ? piece_of(x, e)
                          : SIZE_MAX;
    if (at == SIZE_MAX)
    {
        return NULL;
    }
    litryn_driver_reader reader = {0};
    const piece *p = piece_at(x->numbers->pieces, &reader, at);
    if (e->kind == LITRYN_SEMANTIC_ITEM)
    {
        return e->parent == SIZE_MAX ? NULL : p->entries + e->parent;
    }
    for (size_t k = (size_t)(e - p->entries); k-- > 0;)
    {
        if (p->entries[k].kind == LITRYN_SEMANTIC_FIGURE ||
            p->entries[k].kind == LITRYN_SEMANTIC_TABLE)
        {
            return p->entries + k;
        }
    }
    return NULL;
}

litryn_authored_origin litryn_semantic_written(const litryn_semantic_index *x,
                                               litryn_authored_handle item,
                                               litryn_authored_origin in_item)
{
    litryn_authored_node_info n;
    if (!litryn_authored_handle_is_valid(item) || !in_item.start)
    {
        return in_item;
    }
    if (!x->authored || litryn_authored_result_node(x->authored, item, &n) != LITRYN_OK)
    {
        return (litryn_authored_origin){0};
    }
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        if (litryn_authored_result_origin(x->authored, item, i, &o) == LITRYN_OK &&
            o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            in_item.start += o.start - 1;
            return in_item;
        }
    }
    return (litryn_authored_origin){0};
}

bool litryn_semantic_story_entries(const litryn_semantic_index *x, size_t story, size_t *first,
                                   size_t *count)
{
    *first = *count = 0;
    const story_row *rows = x && x->numbers ? x->numbers->stories.data : NULL;
    for (size_t s = 0; rows && s < x->numbers->stories.length; ++s)
    {
        size_t at;
        size_t end;
        if (rows[s].story != story ||
            !litryn_semantic_story_pieces(x->numbers->pieces, s, &at, &end))
        {
            continue;
        }
        bases before;
        bases after;
        (void)litryn_driver_sequence_bases(x->numbers->pieces, at, before);
        (void)litryn_driver_sequence_bases(x->numbers->pieces, end, after);
        *first = before[COUNT_ENTRIES];
        *count = after[COUNT_ENTRIES] - before[COUNT_ENTRIES];
        return *count > 0;
    }
    return false;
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
    const litryn_u64 any = c->kinds ? c->kinds : (HAS(LITRYN_SEMANTIC_EQUATION) << 1) - 1;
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

const litryn_semantic_reference *litryn_semantic_next_reference(const litryn_semantic_index *x,
                                                                litryn_semantic_records_cursor *c)
{
    const piece *p = records_piece(x, c, HAS_REFERENCE);
    if (!p)
    {
        return NULL;
    }
    const litryn_semantic_reference *r = p->references + c->next++;
    if (c->next == p->reference_count)
    {
        ++c->piece;
        c->next = 0;
    }
    return r;
}

bool litryn_semantic_next_empty(const litryn_semantic_index *x, litryn_semantic_records_cursor *c,
                                litryn_authored_origin *out)
{
    const piece *p = records_piece(x, c, HAS_EMPTY);
    if (!p)
    {
        return false;
    }
    *out = litryn_semantic_written(x, p->from.item, p->empty_bodies[c->next++]);
    if (c->next == p->empty_count)
    {
        ++c->piece;
        c->next = 0;
    }
    return true;
}

size_t litryn_semantic_issue_count(const litryn_semantic_index *x)
{
    return x && x->numbers && x->numbers->found ? x->numbers->found->findings.length : 0;
}

litryn_semantic_issue litryn_semantic_issue_at(const litryn_semantic_index *x, size_t i)
{
    const finding *f = (const finding *)x->numbers->found->findings.data + i;
    const size_t at = litryn_driver_sequence_named(x->numbers->pieces, f->identity);
    litryn_driver_reader reader = {0};
    const piece *p = at == SIZE_MAX ? NULL : piece_at(x->numbers->pieces, &reader, at);
    litryn_semantic_issue out = f->issue;
    out.origin = (litryn_authored_origin){0};
    if (p)
    {
        out.origin = litryn_semantic_written(x, p->from.item,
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
    TRY(litryn_vector_init(&x->changed, allocator, sizeof(litryn_u32), _Alignof(litryn_u32)));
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
