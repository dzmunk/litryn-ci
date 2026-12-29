#ifndef LITRYN_SEMANTIC_FLOW_H
#define LITRYN_SEMANTIC_FLOW_H

#include "litryn/result.h"
#include <stddef.h>

/* A title's inline maths in generated text is its notation between these two marks (never a
 * literal title byte, semantic_index.c), which itemization sets as a maths object
 * (litryn_text_flow_generated_title); its plain text, as bookmarks and search read it, is the TeX
 * between them. */
#define LITRYN_SEMANTIC_MATH_OPEN '\x01'
#define LITRYN_SEMANTIC_MATH_CLOSE '\x02'
#define LITRYN_SEMANTIC_MATH_MARKS "\x01\x02"

/* A tag is mandatory: generated offsets are never source offsets. Occurrences
 * and construction identities are local to the containing derived result. */
typedef enum litryn_flow_domain
{
    LITRYN_FLOW_AUTHORED,
    LITRYN_FLOW_GENERATED,
    LITRYN_FLOW_SOURCE_TRIVIA, /* Proven exterior flow trivia; real source, no Text handle. */
    LITRYN_FLOW_BASELINE,
    LITRYN_FLOW_MIXED
} litryn_flow_domain;

typedef struct litryn_flow_owner
{
    litryn_flow_domain domain;
    size_t occurrence;
    size_t construction;
} litryn_flow_owner;

typedef enum litryn_flow_limit
{
    LITRYN_FLOW_LIMIT_NONE,
    LITRYN_FLOW_LIMIT_VISITS,
    LITRYN_FLOW_LIMIT_BYTES,
    LITRYN_FLOW_LIMIT_RECORDS,
    LITRYN_FLOW_LIMIT_LOGICAL,
    LITRYN_FLOW_LIMIT_DEPTH,
    LITRYN_FLOW_LIMIT_EMPTY,
    LITRYN_FLOW_LIMIT_STORAGE
} litryn_flow_limit;

typedef struct litryn_flow_budget
{
    size_t visits, bytes, records, logical, persistent_empty;
    size_t max_visits, max_bytes, max_records, max_logical, max_depth, max_persistent_empty;
    litryn_flow_limit exceeded;
} litryn_flow_budget;

/* NULL is the existing authored service policy. Explicit realization always
 * supplies positive finite limits. Each producer charges before its work. */
static inline litryn_result litryn_flow_charge(litryn_flow_budget *b, litryn_flow_limit kind,
                                               size_t count)
{
    if (b == NULL)
    {
        return LITRYN_OK;
    }
    size_t *used = kind == LITRYN_FLOW_LIMIT_EMPTY     ? &b->persistent_empty
                   : kind == LITRYN_FLOW_LIMIT_VISITS  ? &b->visits
                   : kind == LITRYN_FLOW_LIMIT_BYTES   ? &b->bytes
                   : kind == LITRYN_FLOW_LIMIT_RECORDS ? &b->records
                                                       : &b->logical;
    const size_t limit = kind == LITRYN_FLOW_LIMIT_EMPTY     ? b->max_persistent_empty
                         : kind == LITRYN_FLOW_LIMIT_VISITS  ? b->max_visits
                         : kind == LITRYN_FLOW_LIMIT_BYTES   ? b->max_bytes
                         : kind == LITRYN_FLOW_LIMIT_RECORDS ? b->max_records
                                                             : b->max_logical;
    if (*used > limit || count > limit - *used)
    {
        b->exceeded = kind;
        return LITRYN_ERROR_LIMIT;
    }
    *used += count;
    return LITRYN_OK;
}
#endif
