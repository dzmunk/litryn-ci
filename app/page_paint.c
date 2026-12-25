#include "page_paint.h"

bool litryn_page_paint_take(void *user, size_t page, const unsigned char *bytes, size_t length,
                            const unsigned char *key, size_t key_length)
{
    litryn_page_paint_writer *writer = user;
    return page < writer->pages && !writer->made[page] &&
           litryn_section_unit_create_keyed(writer->allocator, bytes, length, key, key_length,
                                            &writer->made[page]) == LITRYN_OK;
}

/* An offset in the svg as if no paint were taken, in the svg as it is: less the paint taken from
 * pages ending at or before it. `spans` are the pages' as if nothing were taken. */
size_t litryn_page_paint_offset(size_t at, const size_t *spans, litryn_section_unit *const *made,
                                size_t pages)
{
    size_t taken = 0;
    for (size_t i = 0; i < pages && spans[2 * i + 1] <= at; ++i)
    {
        taken += made[i] ? made[i]->length : 0;
    }
    return at - taken;
}

litryn_result litryn_page_paint_keep(litryn_page_paint_input *input, litryn_allocator allocator,
                                     size_t page, bool blank, bool referred,
                                     litryn_section_unit *previous, litryn_section_unit **out)
{
    const size_t start = input->spans[2 * page];
    const size_t end = input->spans[2 * page + 1];
    const size_t key_start = page ? input->key_ends[page - 1] : 0;
    const size_t key_end = input->key_ends[page];
    litryn_section_unit *made = input->made ? input->made[page] : NULL;
    if (referred)
    {
        if (!previous || made || blank != (previous->key_length == 0) || start != end ||
            key_start != key_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_section_unit_hold(previous);
        *out = previous;
        return LITRYN_OK;
    }
    if (end < start || key_end < key_start || blank != (key_end == key_start))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t key_length = key_end - key_start;
    if (made)
    {
        if (start != end || made->key_length != key_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = made;
        input->made[page] = NULL;
        return LITRYN_OK;
    }
    if (input->key_cursor > input->keys->length ||
        key_length > input->keys->length - input->key_cursor)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *key =
        key_length ? (const unsigned char *)input->keys->data + input->key_cursor : NULL;
    input->key_cursor += key_length;
    return litryn_section_unit_create_keyed(allocator, input->svg + start, end - start, key,
                                            key_length, out);
}
