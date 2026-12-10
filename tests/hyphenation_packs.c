#include "hyphenation_packs.h"
#include <stdlib.h>
#include <string.h>

#include "test_hyphenation_packs.inc"

size_t test_hyphenation_pack_count(void)
{
    return sizeof(test_packs) / sizeof(*test_packs);
}

const char *test_hyphenation_pack(size_t i, const unsigned char **bytes, size_t *length)
{
    *bytes = test_packs[i].bytes;
    *length = test_packs[i].length;
    return test_packs[i].language;
}

litryn_result test_hyphenation_load(void *user, const char *file, size_t length,
                                    litryn_vector *bytes, litryn_hyphenation_liang_supply *out)
{
    (void)user;
    *out = LITRYN_HYPHENATION_LIANG_ABSENT;
    /* A script's word list, `<stem>.words`, or a language's patterns, `<tag>.hyph`. */
    for (size_t i = 0; test_words[i].file; ++i)
    {
        if (strlen(test_words[i].file) == length && !memcmp(test_words[i].file, file, length))
        {
            *out = LITRYN_HYPHENATION_LIANG_LOADED;
            return litryn_vector_append(bytes, test_words[i].bytes, test_words[i].length);
        }
    }
    const char *language = file;
    if (length < 6 || memcmp(file + length - 5, ".hyph", 5))
    {
        return LITRYN_OK;
    }
    length -= 5;
    for (size_t i = 0; i < test_hyphenation_pack_count(); ++i)
    {
        if (strlen(test_packs[i].language) == length &&
            !memcmp(test_packs[i].language, language, length))
        {
            *out = LITRYN_HYPHENATION_LIANG_LOADED;
            return litryn_vector_append(bytes, test_packs[i].bytes, test_packs[i].length);
        }
    }
    return LITRYN_OK;
}

static litryn_hyphenation_liang_registry *made;

static void release(void)
{
    litryn_hyphenation_liang_registry_destroy(made);
}

litryn_hyphenation_liang_registry *test_hyphenation(void)
{
    if (!made && litryn_hyphenation_liang_registry_create(
                     litryn_allocator_system(), test_hyphenation_load, NULL, &made) == LITRYN_OK)
    {
        atexit(release);
    }
    return made;
}
