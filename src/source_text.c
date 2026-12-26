#include "source_text.h"
#include "source_internal.h"
#include <stdint.h>
#include <string.h>

litryn_result litryn_source_text_make(litryn_allocator allocator, size_t length,
                                      litryn_u64 revision, litryn_source_text **out)
{
    if (length > SIZE_MAX - sizeof(litryn_source_text) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *memory = NULL;
    const litryn_result r = litryn_allocate(allocator, sizeof(litryn_source_text) + length + 1,
                                            _Alignof(litryn_source_text), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_text *text = memory;
    *text = (litryn_source_text){
        .allocator = allocator, .references = 1, .revision = revision, .length = length};
    text->bytes[length] = 0;
    *out = text;
    return LITRYN_OK;
}

const litryn_source_text *litryn_source_text_hold(const litryn_source_text *text)
{
    ++((litryn_source_text *)(void *)(uintptr_t)text)->references;
    return text;
}

void litryn_source_text_drop(const litryn_source_text *held)
{
    litryn_source_text *text = (litryn_source_text *)(void *)(uintptr_t)held;
    if (text && !--text->references)
    {
        litryn_deallocate(text->allocator, text, sizeof(*text) + text->length + 1,
                          _Alignof(litryn_source_text));
    }
}

litryn_result litryn_source_text_of(const litryn_source *source, litryn_u64 expected_revision,
                                    const litryn_source_text **out)
{
    if (!source || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (expected_revision != source->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (!source->text)
    {
        litryn_source_text *made = NULL;
        litryn_result r =
            litryn_source_text_make(source->allocator, source->length, source->revision, &made);
        r = r == LITRYN_OK
                ? litryn_source_copy(source, source->revision, 0, source->length, made->bytes)
                : r;
        if (r != LITRYN_OK)
        {
            litryn_source_text_drop(made);
            return r;
        }
        ((litryn_source *)(void *)(uintptr_t)source)->text = made;
    }
    *out = source->text;
    return LITRYN_OK;
}

void litryn_source_text_outdate(const litryn_source_text *text)
{
    if (text)
    {
        ((litryn_source_text *)(void *)(uintptr_t)text)->superseded = true;
        litryn_source_text_drop(text);
    }
}

void litryn_source_text_supersede(litryn_source *source)
{
    litryn_source_text_outdate(source->text);
    source->text = NULL;
}

void litryn_source_text_adopt(litryn_source *source, const litryn_source_text *text)
{
    if (source && text && !source->text && text->revision == source->revision &&
        text->length == source->length)
    {
        source->text = litryn_source_text_hold(text);
    }
}

typedef struct matching
{
    const unsigned char *bytes;
} matching;

static litryn_result match(void *user, const unsigned char *bytes, size_t length)
{
    matching *m = user;
    if (memcmp(m->bytes, bytes, length) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    m->bytes += length;
    return LITRYN_OK;
}

bool litryn_source_text_is(const litryn_source *source, const litryn_source_text *text)
{
    matching m = {.bytes = text->bytes};
    return text->revision == litryn_source_revision(source) &&
           text->length == litryn_source_length(source) &&
           litryn_source_visit(source, text->revision, 0, text->length, match, &m) == LITRYN_OK;
}
