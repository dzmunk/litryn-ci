#ifndef LITRYN_REALIZATION_CHECKS_H
#define LITRYN_REALIZATION_CHECKS_H
#include "content_realize.h"
#include "test.h"
#include "text_bytes.h"
#include <string.h>

static litryn_content_realize_request realization_request(const litryn_content_value *value)
{
    return (litryn_content_realize_request){
        .value = value,
        .root = litryn_content_root(value),
        .identity = 73,
        .baseline = {.font_family = "Requested Serif",
                     .font_family_length = 15,
                     .font_size = {{5, 36, false}, {0, 1, false}},
                     .language = "EN-us",
                     .language_length = 5,
                     .origin_id = 42},
        .limits = {.visits = 100000,
                   .inspected_bytes = 1000000,
                   .records = 200000,
                   .persistent_empty = 10000,
                   .logical_bytes = 1000000,
                   .depth = 40000,
                   /* The deepest probe holds 10001 typography contexts, each with the
                    * paragraph record of every paragraph property. */
                   .storage_bytes = 160 * 1024 * 1024}};
}

static inline bool realization_text(const litryn_content_realization *r, const char *first,
                                    const char *second)
{
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(r), &v) == LITRYN_OK);
    CHECK(v.paragraph_count == (second != NULL ? 2u : first[0] != '\0' ? 1u : 0u));
    const char *expected[] = {first, second};
    for (size_t i = 0; i < v.paragraph_count; ++i)
        CHECK(litryn_text_paragraph_get(&v, i).logical_length == strlen(expected[i]) &&
              memcmp(text_at(&v, litryn_text_paragraph_get(&v, i).logical_start), expected[i],
                     strlen(expected[i])) == 0);
    return true;
}
#endif
