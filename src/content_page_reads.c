#include "content_page_reads.h"
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* What a chunk's read of a page (litryn_reads_page) read, recorded by its reader's origin; its key
 * is made in `text`. */
static litryn_result record_read(const litryn_readings *from, const litryn_driver_read *r,
                                 litryn_vector *text)
{
    if (!r->reader || r->reader - 1 > UINT32_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_handle reader = {.index = (litryn_u32)(r->reader - 1)};
    litryn_authored_origin origin = {0};
    TRY(litryn_authored_result_origin(from->authored, reader, 0, &origin));
    const char *page;
    litryn_vector_clear(text);
    if (r->name >= LITRYN_READ_ID_PAGES)
    {
        /* Its id, and any other of that key: each with its page after it. */
        bool known;
        TRY(litryn_read_value(from, r->name, NULL, text, &known));
        for (size_t at = 0; at < text->length;)
        {
            const char *id = (const char *)text->data + at;
            TRY(litryn_semantic_page_read(from->pages, id, origin, &page));
            at += strlen(id) + 1;
            at += strlen((const char *)text->data + at) + 1;
        }
        return LITRYN_OK;
    }
    if (litryn_read_what(r->name) == LITRYN_READ_FIELD_PAGE)
    {
        TRY(litryn_read_element_key(from, litryn_read_element(r->name), text));
        return litryn_semantic_page_read(from->pages, text->data, origin, &page);
    }
    const litryn_semantic_entry *e =
        from->index ? litryn_semantic_find_element(from->index, litryn_read_element(r->name))
                    : NULL;
    if (!e)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
    litryn_semantic_page_entry(e, key);
    return litryn_semantic_page_read(from->pages, key, origin, &page);
}

static int by_place(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

litryn_result litryn_content_page_reads_record(const litryn_readings *from,
                                               const litryn_driver_sequence *read,
                                               litryn_allocator allocator)
{
    if (!from->pages || !from->pages->reads)
    {
        return LITRYN_OK;
    }
    litryn_vector chunks = {0};
    litryn_vector text = {0};
    const litryn_u64 ranges[][2] = {
        {litryn_read_name(0, LITRYN_READ_ENTRY_PAGE),
         litryn_read_name(0, LITRYN_READ_ENTRY_PAGE + 1)},
        {litryn_read_name(0, LITRYN_READ_FIELD_PAGE),
         litryn_read_name(0, LITRYN_READ_FIELD_PAGE + 1)},
        {LITRYN_READ_ID_PAGES, LITRYN_READ_ID_PAGES + LITRYN_READ_ID_PAGE}};
    litryn_result s = litryn_vector_init(&chunks, allocator, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_init(&text, allocator, 1, 1) : s;
    for (size_t i = 0; s == LITRYN_OK && i < sizeof(ranges) / sizeof(*ranges); ++i)
    {
        s = litryn_driver_sequence_readers(read, ranges[i][0], ranges[i][1], &chunks);
    }
    size_t *at = chunks.data;
    if (s == LITRYN_OK && chunks.length > 1)
    {
        qsort(at, chunks.length, sizeof(*at), by_place);
    }
    for (size_t i = 0; s == LITRYN_OK && i < chunks.length; ++i)
    {
        if (i && at[i] == at[i - 1])
        {
            continue; /* It reads pages of more than one kind. */
        }
        litryn_driver_chunk c;
        s = litryn_driver_sequence_chunk(read, at[i], &c);
        for (size_t k = 0; s == LITRYN_OK && k < c.read_count; ++k)
        {
            s = litryn_reads_page(c.reads[k].name) ? record_read(from, &c.reads[k], &text)
                                                   : LITRYN_OK;
        }
    }
    litryn_vector_destroy(&chunks);
    litryn_vector_destroy(&text);
    return s;
}

/* The page fields of chunk `chunk`'s text, their keys made in `text`. */
static litryn_result chunk_fields(const litryn_readings *from,
                                  const litryn_text_itemization_view *items, size_t chunk,
                                  litryn_vector *text, litryn_held_text *names, litryn_vector *out)
{
    litryn_text_cursor read = {0};
    litryn_content_cursor made = {0};
    const litryn_text_place place = *litryn_text_cursor_seek(&read, items->chunks, chunk);
    size_t last = SIZE_MAX; /* Its text may be more than one contribution. */
    for (size_t m = place.mapping; m < place.mapping + place.chunk->mapping_count; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(items, &read, m);
        if (!mapping.generated_length || mapping.owner.occurrence == last ||
            !litryn_text_context_at(items, mapping.context)->page_field)
        {
            continue;
        }
        last = mapping.owner.occurrence;
        const litryn_content_occurrence field =
            litryn_content_occurrence_at(items->chunks, &made, last);
        litryn_content_page_field set = {.paragraph = place.paragraph,
                                         .logical_start = mapping.logical_start};
        litryn_vector_clear(text);
        TRY(litryn_read_field_key(from, field.authored, field.made, text));
        TRY(litryn_held_text_copy(names, text->data, &set.key));
        TRY(litryn_vector_append(out, &set, 1));
    }
    return LITRYN_OK;
}

litryn_result
litryn_content_realization_page_fields(const litryn_content_realization *result,
                                       const litryn_content_document_context *document,
                                       litryn_held_text *names, litryn_vector *out)
{
    litryn_text_itemization_view items;
    if (!result || !document || !names || !out ||
        litryn_text_itemization_get(litryn_content_realization_items(result), &items) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_driver_sequence *read = litryn_content_realization_chunks(result);
    const litryn_readings from = {
        .graph = document->publishing, .authored = document->authored, .story = document->story};
    litryn_vector chunks = {0};
    litryn_vector text = {0};
    litryn_result s = litryn_vector_init(&chunks, out->allocator, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_init(&text, out->allocator, 1, 1) : s;
    if (s == LITRYN_OK && read)
    {
        s = litryn_driver_sequence_readers(read, litryn_read_name(0, LITRYN_READ_FIELD_PAGE),
                                           litryn_read_name(0, LITRYN_READ_FIELD_PAGE + 1),
                                           &chunks);
    }
    const size_t *at = chunks.data;
    const size_t count = read ? chunks.length : items.chunk_count;
    for (size_t k = 0; s == LITRYN_OK && k < count; ++k)
    {
        s = chunk_fields(&from, &items, read ? at[k] : k, &text, names, out);
    }
    litryn_vector_destroy(&chunks);
    litryn_vector_destroy(&text);
    return s;
}
