#include "native_pages.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

static void part_hold(litryn_page_part *p)
{
    ++p->references;
}

void litryn_page_part_drop(litryn_page_part *p)
{
    if (p && !--p->references)
    {
        litryn_section_segment_drop(p->segment);
        litryn_deallocate(p->allocator, p->name, p->name_length, 1);
        p->release(p);
    }
}

static void hold(void *user, const void *record)
{
    (void)user;
    part_hold((litryn_page_part *)(uintptr_t)record);
}

static void drop(void *user, const void *record)
{
    (void)user;
    litryn_page_part_drop((litryn_page_part *)(uintptr_t)record);
}

static bool found_by(void *user, const void *record, size_t i, litryn_u64 *key)
{
    (void)user;
    const litryn_page_part *p = record;
    if (i > p->key_count)
    {
        return false;
    }
    *key = i ? p->keys[i - 1] : p->hash;
    return true;
}

static const litryn_driver_records records = {.hold = hold, .drop = drop, .key = found_by};

typedef struct page_name
{
    const unsigned char *bytes;
    size_t length;
} page_name;

/* One slot per page in the replacements. The independent verification
 * builds every page and can address the slots by page number. */
typedef struct page_slot
{
    litryn_page_part *part;
    size_t listed; /* One past the index among parts to make, or zero. */
} page_slot;

/* A sequence being built. */
typedef struct building
{
    const litryn_pages_request *request;
    size_t was;                  /* The last sequence's pages; zero without one. */
    litryn_driver_reader reader; /* Of them. */
    litryn_edit_index changed;   /* Those that others stand for now. */
    litryn_vector pages, near;   /* What is made: page numbers, and parts that stood there. */
    page_slot *slots;
    size_t capacity, count, next;
} building;

static page_name name_of(const litryn_pages_request *r, size_t page)
{
    const size_t start = page ? r->ends[page - 1] : 0;
    const size_t length = r->ends[page] - start;
    return (page_name){length ? r->names + start : NULL, length};
}

static litryn_u64 name_hash(page_name name)
{
    return litryn_section_bytes_hash(name.length, name.bytes, name.length);
}

static bool name_same(page_name a, page_name b)
{
    return a.length && a.length == b.length && !memcmp(a.bytes, b.bytes, a.length);
}

static page_name part_name(const litryn_page_part *p)
{
    return (page_name){p->name, p->name_length};
}

typedef struct part_search
{
    page_name name;
    litryn_page_part *found;
} part_search;

static bool name_accept(void *user, size_t i, const void *record)
{
    (void)i;
    part_search *search = user;
    if (!name_same(part_name(record), search->name))
    {
        return false;
    }
    search->found = (litryn_page_part *)(uintptr_t)record;
    return true;
}

/* What page `page` shows while it is pending: what the last page of its number showed; NULL where
 * it is not pending or there is nothing. */
static litryn_page_part *shown_before(building *b, size_t page)
{
    const litryn_pages_request *r = b->request;
    litryn_page_part *p = r->pending && r->pending[page] && page < b->was
                              ? litryn_pages_part(r->last, &b->reader, page)
                              : NULL;
    return p && !(p->flags & LITRYN_PAGE_BLANK) ? p : NULL;
}

static litryn_result row_stands(void *user, size_t was, size_t now, bool *stands)
{
    building *b = user;
    const litryn_page_part *p = litryn_pages_part(b->request->last, &b->reader, was);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *stands = shown_before(b, now) ? was == now : name_same(part_name(p), name_of(b->request, now));
    return LITRYN_OK;
}

static litryn_result page_candidate(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    building *b = user;
    if (shown_before(b, now))
    {
        *was = now >= from && now < end ? now : SIZE_MAX;
    }
    else
    {
        part_search search = {.name = name_of(b->request, now)};
        const size_t at =
            search.name.length
                ? litryn_driver_sequence_lookup(b->request->last->sequence, name_hash(search.name),
                                                from, name_accept, &search)
                : SIZE_MAX;
        *was = at >= from && at < end ? at : SIZE_MAX;
    }
    return LITRYN_OK;
}

/* What page `page`, made again, is known to show; NULL where it must be made. */
static litryn_page_part *part_known(building *b, size_t page)
{
    const litryn_pages_request *r = b->request;
    part_search search = {.name = name_of(r, page), .found = shown_before(b, page)};
    const litryn_rows *const from[] = {b->was ? r->last : NULL, r->earlier};
    for (size_t k = 0; !search.found && search.name.length && k < 2; ++k)
    {
        if (from[k])
        {
            (void)litryn_driver_sequence_lookup(from[k]->sequence, name_hash(search.name), 0,
                                                name_accept, &search);
        }
    }
    return search.found;
}

/* Page `page` among those made; a page of the name of the one listed before it is that one. */
static litryn_result page_list(building *b, size_t page)
{
    const litryn_pages_request *r = b->request;
    const size_t *pages = b->pages.data;
    const size_t count = b->pages.length;
    if (!count || !name_same(name_of(r, pages[count - 1]), name_of(r, page)))
    {
        size_t places[2] = {SIZE_MAX, SIZE_MAX};
        if (b->was)
        {
            litryn_edit_index_places(&b->changed, page, places);
        }
        const size_t at = places[0] != SIZE_MAX ? places[0] : places[1];
        litryn_page_part *near = at != SIZE_MAX ? litryn_pages_part(r->last, &b->reader, at) : NULL;
        TRY(litryn_vector_append(&b->pages, &page, 1));
        TRY(litryn_vector_append(&b->near, &near, 1));
    }
    return LITRYN_OK;
}

/* What is made is named, and every page listed has its part. */
static litryn_result parts_made(building *b, litryn_page_part *const *made)
{
    const litryn_pages_request *r = b->request;
    const size_t *pages = b->pages.data;
    for (size_t k = 0; k < b->pages.length; ++k)
    {
        const page_name name = name_of(r, pages[k]);
        litryn_page_part *p = made[k];
        if (!p || p->name || !p->segment)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (name.length)
        {
            TRY(litryn_allocate(p->allocator, name.length, 1, (void **)&p->name));
            memcpy(p->name, name.bytes, name.length);
            p->name_length = name.length;
            p->hash = name_hash(name);
        }
    }
    for (size_t i = 0; i < b->count; ++i)
    {
        page_slot *slot = b->slots + i;
        litryn_page_part *p = slot->listed ? made[slot->listed - 1] : NULL;
        if (p && slot->part)
        {
            /* Known, and made to see that it is the same. */
            if (!r->same(slot->part, p))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (p)
        {
            part_hold(p);
            slot->part = p;
        }
    }
    return LITRYN_OK;
}

/* The parts of the pages in `changes` and, under verify, of the others made once more. */
static litryn_result parts_find(building *b, const litryn_vector *changes, size_t *made)
{
    const litryn_pages_request *r = b->request;
    litryn_edit_walk walk = litryn_edit_walk_of(changes->data, changes->length);
    const litryn_edit_range whole = {0, 0, r->count};
    const litryn_edit_range *runs = r->verify ? &whole : changes->data;
    const size_t count = r->verify ? 1 : changes->length;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t first = runs[i].start + (b->was && !r->verify ? b->changed.moved[i] : 0);
        if (runs[i].length > b->capacity - b->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t page = first; page < first + runs[i].length; ++page)
        {
            const size_t was = r->verify ? litryn_edit_walk_from(&walk, page) : SIZE_MAX;
            page_slot *slot = b->slots + b->count++;
            *slot = (page_slot){0};
            litryn_page_part *known = NULL;
            if (was == SIZE_MAX)
            {
                known = part_known(b, page);
            }
            else if (r->pending && r->pending[page])
            {
                known = litryn_pages_part(r->last, &b->reader, was);
            }
            if (known)
            {
                part_hold(known);
                slot->part = known;
            }
            /* What a page showed while pending may be of an earlier text: nothing makes it now. */
            if (!known || (r->verify && name_same(part_name(known), name_of(r, page))))
            {
                TRY(page_list(b, page));
                slot->listed = b->pages.length;
            }
        }
    }
    *made = b->pages.length;
    if (!b->pages.length)
    {
        return LITRYN_OK;
    }
    litryn_page_part **parts = NULL;
    const size_t bytes = b->pages.length * sizeof(*parts);
    TRY(litryn_allocate(r->scratch, bytes, _Alignof(litryn_page_part *), (void **)(void *)&parts));
    memset((void *)parts, 0, bytes);
    litryn_result s = r->make(r->user, b->pages.data, b->near.data, b->pages.length, parts);
    s = s == LITRYN_OK ? parts_made(b, parts) : s;
    for (size_t i = 0; i < b->pages.length; ++i)
    {
        litryn_page_part_drop(parts[i]);
    }
    litryn_deallocate(r->scratch, (void *)parts, bytes, _Alignof(litryn_page_part *));
    return s;
}

static litryn_result rows_make(void *user, litryn_row_writer *writer, size_t first, size_t length,
                               const void *prefix)
{
    building *b = user;
    (void)prefix;
    /* Independent rows have no prefix to extend a replacement. The
     * primary walk emits the replacements in order. */
    const size_t start = b->request->verify ? first : b->next;
    if (start > b->count || length > b->count - start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->next = start + length;
    for (size_t i = start; i < b->next; ++i)
    {
        const litryn_page_part *p = b->slots[i].part;
        if (!p)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t count[LITRYN_DRIVER_SPACES] = {1};
        TRY(litryn_row_emit(writer, p, count, p->flags, NULL));
    }
    return LITRYN_OK;
}

static void row_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = ((const litryn_page_part *)chunk->record)->hash;
}

static litryn_result row_equal(void *user, const litryn_driver_chunk *a,
                               const litryn_driver_chunk *b, bool *equal)
{
    const building *of = user;
    const litryn_page_part *x = a->record;
    const litryn_page_part *y = b->record;
    *equal = x == y || (name_same(part_name(x), part_name(y)) && of->request->same(x, y));
    return LITRYN_OK;
}

static litryn_result build(building *b, litryn_edit_list *list, size_t *made, litryn_rows *out)
{
    const litryn_pages_request *r = b->request;
    if (b->was)
    {
        const litryn_row_matcher matcher = {
            .user = b, .stands = row_stands, .candidate = page_candidate};
        TRY(litryn_rows_match(&matcher, b->was, r->count, &list->ranges));
        TRY(litryn_edit_list_settle(list, b->was, r->count, &b->changed));
    }
    else
    {
        const litryn_edit_range all = {0, 0, r->count};
        TRY(litryn_vector_append(&list->ranges, &all, 1));
    }
    const size_t kept = r->verify ? 0 : b->was - litryn_edit_index_replaced(&b->changed);
    const size_t slots = r->count - kept;
    if (slots)
    {
        if (slots > SIZE_MAX / sizeof(*b->slots))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_allocate(r->scratch, slots * sizeof(*b->slots), _Alignof(page_slot),
                            (void **)&b->slots));
        b->capacity = slots;
    }
    TRY(parts_find(b, &list->ranges, made));
    const litryn_row_stage stage = {
        .scratch = r->scratch,
        .store = r->store,
        .count = r->count,
        .records = &records,
        .stage = {.user = b, .shape = row_shape, .equal = row_equal, .verify = r->verify},
        .make = rows_make};
    litryn_stage_count work = {0}; /* The caller's is what its parts took. */
    return litryn_rows_build(&stage, b->was ? r->last : NULL, list->ranges.data,
                             b->was ? list->ranges.length : 0, NULL, &work, out);
}

litryn_result litryn_pages_build(const litryn_pages_request *r, litryn_vector *changes,
                                 size_t *made, litryn_rows *out)
{
    *out = (litryn_rows){0};
    *made = 0;
    building b = {.request = r,
                  .was = r->last ? litryn_driver_sequence_count(r->last->sequence) : 0};
    litryn_edit_list list;
    litryn_result s = litryn_edit_list_init(&list, r->scratch);
    s = s == LITRYN_OK ? litryn_vector_init(&b.pages, r->scratch, sizeof(size_t), _Alignof(size_t))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&b.near, r->scratch, sizeof(litryn_page_part *),
                                            _Alignof(litryn_page_part *))
                       : s;
    s = s == LITRYN_OK ? build(&b, &list, made, out) : s;
    s = s == LITRYN_OK && list.ranges.length
            ? litryn_vector_append(changes, list.ranges.data, list.ranges.length)
            : s;
    for (size_t i = 0; i < b.count; ++i)
    {
        litryn_page_part_drop(b.slots[i].part);
    }
    litryn_deallocate(r->scratch, b.slots, b.capacity * sizeof(*b.slots), _Alignof(page_slot));
    litryn_vector_destroy(&b.near);
    litryn_vector_destroy(&b.pages);
    litryn_edit_list_destroy(&list);
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(out->sequence);
        *out = (litryn_rows){0};
    }
    return s;
}
