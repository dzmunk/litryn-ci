#include "plan_stores.h"

#include "text_layout.h"

#include <string.h>

typedef struct slot
{
    char *id; /* Its story's, whole, in id_bytes allocated bytes. */
    size_t id_bytes;
    /* By litryn_publication_store_use, each made at its first use but the first composition's,
     * made with the slot: the sizing one its partner, the placed one joined to them. */
    litryn_paragraph_reuse *stores[LITRYN_PUBLICATION_STORE_USES];
} slot;

void litryn_plan_stores_init(litryn_plan_stores *p, litryn_allocator allocator)
{
    *p = (litryn_plan_stores){.allocator = allocator};
    /* Allocates nothing: it cannot fail for a valid allocator. */
    (void)litryn_vector_init(&p->slots, allocator, sizeof(slot), _Alignof(slot));
}

static void slot_release(litryn_plan_stores *p, const slot *s)
{
    for (size_t i = 0; i < LITRYN_PUBLICATION_STORE_USES; ++i)
    {
        litryn_text_layout_reuse_destroy(s->stores[i]);
    }
    litryn_deallocate(p->allocator, s->id, s->id_bytes, 1);
}

void litryn_plan_stores_destroy(litryn_plan_stores *p)
{
    const slot *slots = p->slots.data;
    for (size_t i = 0; i < p->slots.length; ++i)
    {
        slot_release(p, &slots[i]);
    }
    litryn_vector_destroy(&p->slots);
    *p = (litryn_plan_stores){0};
}

void litryn_plan_stores_number(litryn_plan_stores *p, litryn_paragraph_reuse *store)
{
    /* An identity names one store's paragraph wherever its results meet: 2^40 identities a store,
     * a width no session reaches (a store past the last range gives none). */
    const litryn_u64 width = UINT64_C(1) << 40;
    if (p->made < UINT64_MAX / width - 1)
    {
        ++p->made;
        litryn_text_layout_reuse_identities(store, p->made * width, p->made * width + width - 1);
    }
    else
    {
        litryn_text_layout_reuse_identities(store, 0, 0);
    }
}

static litryn_result store_make(litryn_plan_stores *p, litryn_paragraph_reuse **out)
{
    const litryn_result r = litryn_text_layout_reuse_create(p->allocator, out);
    if (r == LITRYN_OK)
    {
        litryn_plan_stores_number(p, *out);
    }
    return r;
}

/* A slot of the story `id`, its first composition's store made. */
static litryn_result slot_add(litryn_plan_stores *p, const char *id)
{
    slot made = {.id_bytes = strlen(id) + 1};
    litryn_result r = litryn_allocate(p->allocator, made.id_bytes, 1, (void **)&made.id);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memcpy(made.id, id, made.id_bytes);
    r = store_make(p, &made.stores[LITRYN_PUBLICATION_STORE_FIRST]);
    r = r == LITRYN_OK ? litryn_vector_append(&p->slots, &made, 1) : r;
    if (r != LITRYN_OK)
    {
        slot_release(p, &made);
    }
    return r;
}

/* The slot of the story `id`, searched from `at`, where it stands when the stories keep their
 * order; the slots' count when there is none. */
static size_t slot_of(const litryn_plan_stores *p, const char *id, size_t at)
{
    const slot *slots = p->slots.data;
    for (size_t k = 0; k < p->slots.length; ++k)
    {
        const size_t i = (at + k) % p->slots.length;
        if (!strcmp(slots[i].id, id))
        {
            return i;
        }
    }
    return p->slots.length;
}

/* Releases the slots of stories `graph` has not, keeping the others' order. */
static void slots_retain(litryn_plan_stores *p, const litryn_publishing_view *graph)
{
    slot *slots = p->slots.data;
    size_t kept = 0;
    for (size_t i = 0; i < p->slots.length; ++i)
    {
        bool retained = false;
        for (size_t k = 0; k < graph->story_count && !retained; ++k)
        {
            retained = !strcmp(slots[i].id, graph->stories[(i + k) % graph->story_count].id);
        }
        if (retained)
        {
            slots[kept++] = slots[i];
        }
        else
        {
            slot_release(p, &slots[i]);
        }
    }
    p->slots.length = kept;
}

void litryn_plan_stores_clear(litryn_plan_stores *p)
{
    slots_retain(p, &(litryn_publishing_view){0});
}

litryn_result litryn_plan_stores_take(litryn_plan_stores *p, const litryn_publishing_view *graph,
                                      const litryn_font_opentype *fonts,
                                      litryn_publication_store_use use,
                                      litryn_paragraph_reuse **out)
{
    if (p->fonts != fonts)
    {
        litryn_plan_stores_clear(p);
    }
    slots_retain(p, graph);
    p->fonts = fonts;
    for (size_t k = 0; k < graph->story_count; ++k)
    {
        const size_t at = slot_of(p, graph->stories[k].id, k);
        if (at == p->slots.length)
        {
            const litryn_result r = slot_add(p, graph->stories[k].id);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        litryn_paragraph_reuse **stores = ((slot *)p->slots.data)[at].stores;
        litryn_paragraph_reuse *first = stores[LITRYN_PUBLICATION_STORE_FIRST];
        if (!stores[use])
        {
            const litryn_result r = store_make(p, &stores[use]);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (use == LITRYN_PUBLICATION_STORE_SIZING)
            {
                /* The first composition finds what sizing searched, and sizing what the
                 * compositions did, since the two keys of a position-free paragraph are equal
                 * (disjoint identities). */
                litryn_text_layout_reuse_partner(first, stores[use]);
            }
            else
            {
                /* A later composition reads the pages and wraps the first one set, which edits
                 * rarely move: its plans stay here while the first one's stay there. */
                litryn_text_layout_reuse_join(first, stores[use]);
            }
        }
        out[k] = stores[use];
    }
    return LITRYN_OK;
}
