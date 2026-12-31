/* What the compositions of publications left of each story, and which of it a composition sets out
 * from (native_publication_internal.h "Story results"). */
#include "native_publication_internal.h"
#include "text_layout.h"
#include <string.h>

static size_t id_hash(const char *id)
{
    size_t h = (size_t)14695981039346656037ULL;
    for (; *id; ++id)
    {
        h = (h ^ (unsigned char)*id) * (size_t)1099511628211ULL;
    }
    return h;
}

static void set_init(litryn_story_set *s, litryn_allocator a)
{
    litryn_held_text_init(&s->names, a);
    /* These allocate nothing: they cannot fail for a valid allocator. */
    (void)litryn_vector_init(&s->entries, a, sizeof(litryn_story_entry),
                             _Alignof(litryn_story_entry));
    (void)litryn_vector_init(&s->slots, a, sizeof(size_t), _Alignof(size_t));
}

static void slot_take(litryn_story_set *s, const char *id, size_t entry)
{
    size_t *slots = s->slots.data;
    const size_t mask = s->slots.length - 1;
    size_t at = id_hash(id) & mask;
    while (slots[at])
    {
        at = (at + 1) & mask;
    }
    slots[at] = entry + 1;
}

/* Room for `count` entries in all, at most half as many as slots: none added until then moves. */
static litryn_result set_reserve(litryn_story_set *s, size_t count)
{
    size_t slots = s->slots.length ? s->slots.length : 8;
    while (slots / 2 < count)
    {
        if (slots > SIZE_MAX / 2 / sizeof(size_t))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        slots *= 2;
    }
    TRY(litryn_vector_reserve(&s->entries, count));
    if (slots == s->slots.length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(&s->slots, slots));
    s->slots.length = slots;
    memset(s->slots.data, 0, slots * sizeof(size_t));
    const litryn_story_entry *e = s->entries.data;
    for (size_t i = 0; i < s->entries.length; ++i)
    {
        slot_take(s, e[i].id, i);
    }
    return LITRYN_OK;
}

static litryn_result set_add(litryn_story_set *s, const char *id, litryn_story_entry **out)
{
    litryn_story_entry e = {0};
    TRY(set_reserve(s, s->entries.length + 1));
    TRY(litryn_held_text_copy(&s->names, id, &e.id));
    TRY(litryn_vector_append(&s->entries, &e, 1));
    slot_take(s, e.id, s->entries.length - 1);
    *out = (litryn_story_entry *)s->entries.data + s->entries.length - 1;
    return LITRYN_OK;
}

/* The entry of the story `id`, tried first at `near`, where it stands while the stories keep their
 * order; NULL for none. */
static litryn_story_entry *set_find(const litryn_story_set *s, const char *id, size_t near)
{
    litryn_story_entry *e = s->entries.data;
    if (near < s->entries.length && !strcmp(e[near].id, id))
    {
        return &e[near];
    }
    const size_t *slots = s->slots.data;
    const size_t mask = s->slots.length - 1;
    for (size_t at = s->slots.length ? id_hash(id) & mask : 0; s->slots.length && slots[at];
         at = (at + 1) & mask)
    {
        if (!strcmp(e[slots[at] - 1].id, id))
        {
            return &e[slots[at] - 1];
        }
    }
    return NULL;
}

void litryn_story_continuation_end(litryn_story_result *r)
{
    if (r->native.continuation)
    {
        litryn_text_layout_continuation_destroy(r->native.continuation);
        r->native.continuation = NULL;
        litryn_story_result_release(r->continued_from.result);
        r->continued_from = (litryn_story_last){0};
        litryn_vector_destroy(&r->continued_styles);
    }
}

void litryn_story_result_release(litryn_story_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    r->charged = NULL;
    litryn_story_continuation_end(r);
    litryn_vector_destroy(&r->continued_styles);
    litryn_native_presentation_destroy(&r->native);
    litryn_story_evaluation_destroy(&r->evaluation);
    litryn_vector_destroy(&r->reads);
    litryn_vector_destroy(&r->fields);
    litryn_held_text_destroy(&r->page_names);
    litryn_page_asked_destroy(&r->asked);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_story_result));
}

/* A layout's continuation serves the captures that go on past its stop, and ends with the last
 * entry that holds it for them. */
static void continued_let_go(litryn_story_entry *e)
{
    litryn_story_result *c = e->continued;
    e->continued = NULL;
    if (c && !--c->continuing)
    {
        litryn_story_continuation_end(c);
    }
    litryn_story_result_release(c);
}

static void set_destroy(litryn_story_set *s)
{
    litryn_story_entry *e = s->entries.data;
    for (size_t i = 0; i < s->entries.length; ++i)
    {
        continued_let_go(&e[i]);
        litryn_story_result_release(e[i].result);
        litryn_text_layout_reuse_destroy(e[i].plans);
    }
    litryn_vector_destroy(&s->entries);
    litryn_vector_destroy(&s->slots);
    litryn_held_text_destroy(&s->names);
}

void litryn_story_state_release(litryn_story_state *s)
{
    if (s && !--s->references)
    {
        set_destroy(&s->stories);
        litryn_copies_release(s->copies);
        litryn_story_inputs_release(s->inputs);
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_story_state));
    }
}

const litryn_story_entry *litryn_story_state_find(const litryn_story_state *s, const char *id,
                                                  size_t near)
{
    return s ? set_find(&s->stories, id, near) : NULL;
}

litryn_result litryn_story_state_add(litryn_story_state *s, const char *id,
                                     litryn_story_entry **out)
{
    return set_add(&s->stories, id, out);
}

void litryn_story_state_keep(litryn_story_state *s, litryn_story_entry *e,
                             litryn_story_result *result, litryn_story_result *continued)
{
    /* Beside the result: the continued one, where it is another, and the one its continuation
     * reads, where that is neither. */
    const litryn_story_result *from = continued ? continued->continued_from.result : NULL;
    const size_t apart = (continued && continued != result ? continued->bytes : 0) +
                         (from && from != result && from != continued ? from->bytes : 0);
    const size_t room = s->limit - s->bytes;
    if (apart > room || result->bytes > room - apart)
    {
        return;
    }
    s->bytes += result->bytes + apart;
    e->result = result;
    ++result->references;
    if (continued)
    {
        e->continued = continued;
        ++continued->references;
        ++continued->continuing;
    }
}

void litryn_story_state_keep_copies(litryn_story_state *s, const litryn_copies *copies,
                                    size_t bytes)
{
    if (bytes <= s->limit - s->bytes)
    {
        s->bytes += bytes;
        s->copies = litryn_copies_hold(copies);
    }
}

/* No results may be taken from. */
static void take_none(litryn_story_store *store)
{
    litryn_story_state_release(store->taken);
    store->taken = NULL;
    store->settled = 0;
    litryn_vector_clear(&store->restyled);
}

/* What the evaluations read that follows from the source, the files and the trust alone, and what
 * every layout does; and whose results may be taken from with that. */
static litryn_result settled_inputs(litryn_allocator allocator,
                                    const litryn_native_publication_request *q,
                                    const litryn_publishing_view *graph, litryn_story_inputs **out)
{
    litryn_story_store *store = q->stories;
    /* Packs a retry may since have supplied (text_layout.h). */
    const litryn_u64 layout[] = {(litryn_u64)(uintptr_t)q->fonts,
                                 litryn_text_layout_hyphenation_generation(q->hyphenation)};
    TRY(litryn_story_inputs_create(allocator, &q->document, graph, out));
    TRY(litryn_vector_append(&(*out)->shared, layout, sizeof(layout)));
    litryn_story_state *const states[2] = {store->basis, store->latest};
    take_none(store);
    for (size_t k = 0; k < 2 && !store->taken; ++k)
    {
        bool shared;
        TRY(litryn_story_inputs_settled(*out, litryn_story_state_inputs(states[k]), &shared,
                                        &store->settled, &store->restyled));
        if (shared)
        {
            store->taken = states[k];
            ++store->taken->references;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_story_store_settle(const litryn_native_publication_request *q,
                                        const litryn_publishing_view *graph,
                                        litryn_allocator allocator)
{
    litryn_story_store *store = q->stories;
    take_none(store);
    if (!store->limit)
    {
        return LITRYN_OK;
    }
    litryn_story_inputs *x = NULL;
    const litryn_result r = settled_inputs(allocator, q, graph, &x);
    litryn_story_inputs_release(x);
    return r;
}

/* The state's inputs: those of the state taken from where they are the same. */
static litryn_result state_inputs(litryn_story_state *s, const litryn_native_publication_request *q,
                                  const litryn_publishing_view *graph)
{
    TRY(settled_inputs(s->allocator, q, graph, &s->inputs));
    TRY(litryn_story_inputs_index(s->inputs, &q->document.document));
    const litryn_story_state *from = q->stories->taken;
    unsigned same;
    if (litryn_story_inputs_same(litryn_story_state_inputs(from), s->inputs, &same) &&
        same == LITRYN_STORY_READS_ALL)
    {
        litryn_story_inputs_release(s->inputs);
        s->inputs = litryn_story_inputs_hold(from->inputs);
    }
    return LITRYN_OK;
}

litryn_result litryn_story_store_open(const litryn_native_publication_request *q,
                                      const litryn_publishing_view *graph, litryn_story_state **out)
{
    litryn_story_store *store = q->stories;
    take_none(store);
    litryn_story_state *s = NULL;
    TRY(litryn_allocate(store->allocator, sizeof(*s), _Alignof(litryn_story_state), (void **)&s));
    *s = (litryn_story_state){.allocator = store->allocator,
                              .references = 1,
                              .revision = q->document.revision,
                              .fonts = q->fonts,
                              .limit = store->limit};
    set_init(&s->stories, store->allocator);
    litryn_result r = set_reserve(&s->stories, graph->single_story_count);
    if (r == LITRYN_OK && store->limit)
    {
        r = state_inputs(s, q, graph);
    }
    if (r != LITRYN_OK)
    {
        litryn_story_state_release(s);
        return r;
    }
    *out = s;
    return LITRYN_OK;
}

void litryn_story_store_close(litryn_story_store *store, litryn_story_state *s)
{
    litryn_story_state_release(store->latest);
    store->latest = s;
}

litryn_result litryn_story_store_plans(const litryn_story_store *store, const char *id, size_t near,
                                       const litryn_font_opentype *fonts,
                                       litryn_paragraph_reuse **out)
{
    const litryn_story_entry *last = store->basis && store->basis->fonts == fonts
                                         ? litryn_story_state_find(store->basis, id, near)
                                         : NULL;
    const litryn_story_entry *made = set_find(&store->lent, id, near);
    const litryn_paragraph_reuse *from = last ? last->plans : NULL;
    const litryn_paragraph_reuse *lent = made ? made->plans : NULL;
    if (lent && (!from || litryn_text_layout_reuse_renewed(lent)))
    {
        from = lent;
        lent = NULL;
    }
    litryn_paragraph_reuse *plans = NULL;
    TRY(litryn_text_layout_reuse_branch(from ? from : store->root, &plans));
    litryn_text_layout_reuse_partner(plans, lent);
    *out = plans;
    return LITRYN_OK;
}

litryn_result litryn_story_store_lend(litryn_story_store *store, const char *id, size_t near,
                                      litryn_paragraph_reuse *plans)
{
    if (!plans)
    {
        return LITRYN_OK;
    }
    litryn_text_layout_reuse_partner(plans, NULL);
    litryn_story_entry *e = set_find(&store->lent, id, near);
    const litryn_result r = e ? LITRYN_OK : set_add(&store->lent, id, &e);
    if (r != LITRYN_OK)
    {
        litryn_text_layout_reuse_destroy(plans);
        return r;
    }
    litryn_text_layout_reuse_destroy(e->plans);
    e->plans = plans;
    return LITRYN_OK;
}

litryn_result litryn_story_store_create(litryn_allocator a, size_t retained_limit,
                                        litryn_story_store **out)
{
    if (!litryn_allocator_is_valid(a) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_story_store *store = NULL;
    TRY(litryn_allocate(a, sizeof(*store), _Alignof(litryn_story_store), (void **)&store));
    *store = (litryn_story_store){.allocator = a, .limit = retained_limit, .shown = SIZE_MAX};
    set_init(&store->lent, a);
    litryn_result r = litryn_vector_init(&store->restyled, a, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK ? litryn_text_layout_reuse_create(a, &store->root) : r;
    if (r != LITRYN_OK)
    {
        litryn_story_store_destroy(store);
        return r;
    }
    *out = store;
    return LITRYN_OK;
}

void litryn_story_store_destroy(litryn_story_store *store)
{
    if (store)
    {
        litryn_story_store_abandon(store);
        for (size_t l = 0; l < LITRYN_STORY_COMPOSITIONS; ++l)
        {
            litryn_story_state_release(store->records[l]);
        }
        litryn_vector_destroy(&store->restyled);
        litryn_text_layout_reuse_destroy(store->root);
        litryn_deallocate(store->allocator, store, sizeof(*store), _Alignof(litryn_story_store));
    }
}

litryn_result litryn_story_store_story_plans(const litryn_story_store *store,
                                             const litryn_paragraph_reuse *last,
                                             litryn_paragraph_reuse **out)
{
    return litryn_text_layout_reuse_branch(last ? last : store->root, out);
}

/* Its stories' later captures lay their text out again. */
static void state_continued_end(litryn_story_state *s)
{
    litryn_story_entry *e = s ? s->stories.entries.data : NULL;
    for (size_t i = 0; s && i < s->stories.entries.length; ++i)
    {
        continued_let_go(&e[i]);
    }
}

void litryn_story_store_abandon(litryn_story_store *store)
{
    if (!store)
    {
        return;
    }
    for (size_t l = 0; l < LITRYN_STORY_COMPOSITIONS; ++l)
    {
        litryn_story_state_release(store->pending[l]);
        store->pending[l] = NULL;
    }
    litryn_story_store_close(store, NULL);
    const litryn_allocator a = store->allocator;
    set_destroy(&store->lent);
    set_init(&store->lent, a);
    take_none(store);
    store->basis = NULL;
    store->label = 0;
}

void litryn_story_store_compose(litryn_story_store *store, unsigned page_pass, unsigned wrap_pass)
{
    if (!store)
    {
        return;
    }
    const size_t label = (size_t)(page_pass - 1) * LITRYN_PUBLISHING_WRAP_PASSES + (wrap_pass - 1);
    store->label = label;
    take_none(store);
    store->basis = NULL;
    for (size_t l = label + 1; l-- > 0 && !store->basis;)
    {
        store->basis = store->records[l];
    }
    for (size_t l = label; l-- > 0 && !store->basis;)
    {
        store->basis = store->pending[l];
    }
}

void litryn_story_store_composed(litryn_story_store *store)
{
    if (store && store->latest)
    {
        litryn_story_state_release(store->pending[store->label]);
        store->pending[store->label] = store->latest;
        ++store->latest->references;
    }
}

static bool reads_same(const litryn_vector *a, const litryn_vector *b)
{
    const litryn_semantic_page *x = a->data;
    const litryn_semantic_page *y = b->data;
    bool same = a->length == b->length;
    for (size_t k = 0; same && k < a->length; ++k)
    {
        same = !strcmp(x[k].label, y[k].label) && !strcmp(x[k].page, y[k].page);
    }
    return same;
}

/* A story equal in the two takes the shown one's result, so that its next edit is composed once for
 * both (a text that read pages, and no longer does, has a result of its own in each). */
static void state_follow(litryn_story_state *s, const litryn_story_state *shown)
{
    unsigned same;
    if (!litryn_story_inputs_same(s->inputs, litryn_story_state_inputs(shown), &same))
    {
        return;
    }
    litryn_story_entry *e = s->stories.entries.data;
    for (size_t i = 0; i < s->stories.entries.length; ++i)
    {
        const litryn_story_entry *x = set_find(&shown->stories, e[i].id, i);
        if (!x || !x->result || !e[i].result || x->result == e[i].result ||
            !reads_same(&x->result->reads, &e[i].result->reads) ||
            !litryn_story_stands(&x->result->evaluation.key, shown->inputs, s->inputs, same,
                                 &e[i].result->evaluation.key))
        {
            continue;
        }
        litryn_story_result_release(e[i].result);
        litryn_text_layout_reuse_destroy(e[i].plans);
        e[i].result = x->result;
        e[i].plans = litryn_text_layout_reuse_hold(x->plans);
        ++x->result->references;
    }
}

/* Its results' keys let go of texts their source has moved past (litryn_story_key_settle). */
static void state_settle(litryn_story_state *s, litryn_u64 revision)
{
    const litryn_story_entry *e = s->stories.entries.data;
    litryn_copies_settle(s->copies, revision);
    for (size_t i = 0; i < s->stories.entries.length; ++i)
    {
        litryn_story_result *const kept[3] = {e[i].result, e[i].continued,
                                              e[i].continued ? e[i].continued->continued_from.result
                                                             : NULL};
        for (size_t k = 0; k < 3; ++k)
        {
            if (kept[k])
            {
                /* A failure only keeps the text longer. */
                (void)litryn_story_key_settle(&kept[k]->evaluation.key, revision, s->allocator);
            }
        }
    }
}

void litryn_story_store_commit(litryn_story_store *store, litryn_u64 revision)
{
    if (!store || !store->pending[store->label])
    {
        litryn_story_store_abandon(store);
        return;
    }
    for (size_t l = 0; l < LITRYN_STORY_COMPOSITIONS; ++l)
    {
        litryn_story_state_release(store->records[l]);
        store->records[l] = store->pending[l];
        store->pending[l] = NULL;
    }
    store->shown = store->label;
    for (size_t l = 0; l <= store->shown; ++l)
    {
        litryn_story_state *s = store->records[l];
        if (s && l < store->shown)
        {
            state_continued_end(s);
            state_follow(s, store->records[store->shown]);
        }
        if (s)
        {
            state_settle(s, revision);
        }
    }
    litryn_story_store_abandon(store);
}
