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

/* A sequence being built. */
typedef struct building
{
    const litryn_pages_request *request;
    size_t was;                  /* The last sequence's pages; zero without one. */
    litryn_driver_reader reader; /* Of them. */
    litryn_edit_index changed;   /* Those that others stand for now. */
    litryn_vector pages, near;   /* What is made: page numbers, and parts that stood there. */
    size_t *listed;              /* Per page, one past which of those it is; zero for none. */
    litryn_page_part **parts;    /* Per page, what its row is made of, a reference; or NULL. */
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

/* A search for a page of a name among the rows [from, end) of a sequence. */
typedef struct name_search
{
    page_name name;
    size_t from, end;
} name_search;

static bool name_accept(void *user, size_t i, const void *record)
{
    const name_search *s = user;
    return i >= s->from && i < s->end && name_same(part_name(record), s->name);
}

static size_t name_find(const litryn_rows *rows, page_name name, size_t from, size_t end)
{
    name_search s = {name, from, end};
    return name.length ? litryn_driver_sequence_lookup(rows->sequence, name_hash(name), SIZE_MAX,
                                                       name_accept, &s)
                       : SIZE_MAX;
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

static litryn_result row_find(void *user, size_t now, size_t from, size_t end, size_t *was)
{
    building *b = user;
    if (shown_before(b, now))
    {
        *was = now >= from && now < end ? now : SIZE_MAX;
    }
    else
    {
        *was = name_find(b->request->last, name_of(b->request, now), from, end);
    }
    return LITRYN_OK;
}

/* What page `page`, made again, is known to show; NULL where it must be made. */
static litryn_page_part *part_known(building *b, size_t page)
{
    const litryn_pages_request *r = b->request;
    litryn_page_part *p = shown_before(b, page);
    const litryn_rows *const from[] = {b->was ? r->last : NULL, r->earlier};
    for (size_t k = 0; !p && k < 2; ++k)
    {
        const size_t at = from[k] ? name_find(from[k], name_of(r, page), 0, SIZE_MAX) : SIZE_MAX;
        litryn_driver_reader reader = {0};
        p = at != SIZE_MAX ? litryn_pages_part(from[k], &reader, at) : NULL;
    }
    return p;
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
    b->listed[page] = b->pages.length;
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
    for (size_t page = 0; page < r->count; ++page)
    {
        litryn_page_part *p = b->listed[page] ? made[b->listed[page] - 1] : NULL;
        if (p && b->parts[page])
        {
            /* Known, and made to see that it is the same. */
            if (!r->same(b->parts[page], p))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (p)
        {
            part_hold(p);
            b->parts[page] = p;
        }
    }
    return LITRYN_OK;
}

/* The parts of the pages in `changes` and, under verify, of the others made once more. */
static litryn_result parts_find(building *b, const litryn_vector *changes, size_t *made)
{
    const litryn_pages_request *r = b->request;
    litryn_edit_walk walk = litryn_edit_walk_of(changes->data, changes->length);
    for (size_t page = 0; page < r->count; ++page)
    {
        const size_t was = litryn_edit_walk_from(&walk, page);
        const bool changed = was == SIZE_MAX;
        if (!changed && !r->verify)
        {
            continue;
        }
        litryn_page_part *known = NULL;
        if (changed)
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
            b->parts[page] = known;
        }
        /* What a page showed while pending may be of an earlier text: nothing makes it now. */
        if (!known || (r->verify && name_same(part_name(known), name_of(r, page))))
        {
            TRY(page_list(b, page));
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
    const building *b = user;
    (void)prefix;
    for (size_t page = first; page < first + length; ++page)
    {
        const litryn_page_part *p = b->parts[page];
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
        const litryn_row_matcher matcher = {b, row_stands, row_find};
        TRY(litryn_rows_match(&matcher, b->was, r->count, &list->ranges));
        TRY(litryn_edit_list_settle(list, b->was, r->count, &b->changed));
    }
    else
    {
        const litryn_edit_range all = {0, 0, r->count};
        TRY(litryn_vector_append(&list->ranges, &all, 1));
    }
    if (r->count)
    {
        TRY(litryn_allocate(r->scratch, r->count * sizeof(*b->listed), _Alignof(size_t),
                            (void **)&b->listed));
        memset(b->listed, 0, r->count * sizeof(*b->listed));
        TRY(litryn_allocate(r->scratch, r->count * sizeof(*b->parts), _Alignof(litryn_page_part *),
                            (void **)(void *)&b->parts));
        memset((void *)b->parts, 0, r->count * sizeof(*b->parts));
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
    for (size_t page = 0; b.parts && page < r->count; ++page)
    {
        litryn_page_part_drop(b.parts[page]);
    }
    litryn_deallocate(r->scratch, (void *)b.parts, b.parts ? r->count * sizeof(*b.parts) : 0,
                      _Alignof(litryn_page_part *));
    litryn_deallocate(r->scratch, b.listed, b.listed ? r->count * sizeof(*b.listed) : 0,
                      _Alignof(size_t));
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
