/* What a PDF keeps from its first page to its end: lists charged to the writer's storage budget as
 * they grow, and the tables in which what is kept once is found again. */
#include "text_svg_internal.h"

litryn_result litryn_text_svg_pdf_charge(writer *w, size_t bytes)
{
    if (w->temporary_bytes > w->limits.storage_bytes ||
        w->bytes.capacity > w->limits.storage_bytes - w->temporary_bytes ||
        bytes > w->limits.storage_bytes - w->temporary_bytes - w->bytes.capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->temporary_bytes += bytes;
    if (w->temporary_bytes + w->bytes.capacity > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes + w->bytes.capacity;
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_array(writer *w, size_t count, size_t width, size_t alignment,
                                        void **out)
{
    *out = NULL;
    if (!count)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_text_svg_pdf_charge(w, count * width));
    const litryn_result r = litryn_allocate(w->bytes.allocator, count * width, alignment, out);
    w->temporary_bytes -= r == LITRYN_OK ? 0 : count * width;
    return r;
}

void litryn_text_svg_pdf_array_release(writer *w, void *array, size_t count, size_t width,
                                       size_t alignment)
{
    if (array)
    {
        litryn_deallocate(w->bytes.allocator, array, count * width, alignment);
        w->temporary_bytes -= count * width;
    }
}

litryn_result litryn_text_svg_pdf_room(writer *w, litryn_vector *list, size_t more)
{
    if (more <= list->capacity - list->length)
    {
        return LITRYN_OK;
    }
    if (more > SIZE_MAX / 2 - list->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t before = list->capacity;
    size_t want = before > 8 ? before * 2 : 16;
    want = want < list->length + more ? list->length + more : want;
    if (want > SIZE_MAX / list->element_size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_text_svg_pdf_charge(w, (want - before) * list->element_size));
    const litryn_result r = litryn_vector_reserve_exact(list, want);
    w->temporary_bytes -= r == LITRYN_OK ? 0 : (want - before) * list->element_size;
    return r;
}

litryn_result litryn_text_svg_pdf_push(writer *w, litryn_vector *list, const void *element)
{
    TRY(litryn_text_svg_pdf_room(w, list, 1));
    return litryn_vector_append(list, element, 1);
}

void litryn_text_svg_pdf_list_release(writer *w, litryn_vector *list)
{
    w->temporary_bytes -= list->capacity * list->element_size;
    litryn_vector_destroy(list);
    *list = (litryn_vector){0};
}

/* The place of `hash` and `key` in the table's slots: what matches, or the free one it would take.
 */
static size_t table_probe(const pdf_table *t, litryn_u32 hash, const writer *w,
                          litryn_text_svg_pdf_same_fn same, const void *key)
{
    size_t at = hash & (t->slots - 1);
    while (t->at[at].next && (t->at[at].hash != hash || !same || !same(w, t->at[at].next - 1, key)))
    {
        at = (at + 1) & (t->slots - 1);
    }
    return at;
}

static litryn_result table_grow(writer *w, pdf_table *t)
{
    if (t->slots > SIZE_MAX / 2 || t->count >= UINT32_MAX / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    pdf_table grown = {.slots = t->slots ? t->slots * 2 : 64, .count = t->count};
    TRY(litryn_text_svg_pdf_array(w, grown.slots, sizeof(pdf_slot), _Alignof(pdf_slot),
                                  (void **)&grown.at));
    if (!grown.at)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memset(grown.at, 0, grown.slots * sizeof(pdf_slot));
    for (size_t i = 0; i < t->slots; ++i)
    {
        if (t->at[i].next)
        {
            grown.at[table_probe(&grown, t->at[i].hash, w, NULL, NULL)] = t->at[i];
        }
    }
    litryn_text_svg_pdf_table_release(w, t);
    *t = grown;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_find(writer *w, pdf_table *t, litryn_u64 hash,
                                       litryn_text_svg_pdf_same_fn same, const void *key,
                                       size_t *out)
{
    if (t->count >= t->slots / 2)
    {
        TRY(table_grow(w, t));
    }
    const litryn_u32 folded = (litryn_u32)(hash ^ hash >> 32);
    pdf_slot *slot = &t->at[table_probe(t, folded, w, same, key)];
    if (!slot->next)
    {
        *slot = (pdf_slot){.next = (litryn_u32)++t->count, .hash = folded};
    }
    *out = slot->next - 1;
    return LITRYN_OK;
}

void litryn_text_svg_pdf_table_release(writer *w, pdf_table *t)
{
    litryn_text_svg_pdf_array_release(w, t->at, t->slots, sizeof(pdf_slot), _Alignof(pdf_slot));
    *t = (pdf_table){0};
}
