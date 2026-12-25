#ifndef LITRYN_NATIVE_PROOF_H
#define LITRYN_NATIVE_PROOF_H
#include "publishing.h"

/* Native composition result, indexed by current graph story order (including
 * parent furniture). Nonzero flags block complete proof output; querying them
 * grants no edit permission. No serialization/layout policy override exists. */
enum
{
    LITRYN_NATIVE_PROOF_OVERSET = 1u,
    LITRYN_NATIVE_PROOF_UNPLACED = 2u,
    LITRYN_NATIVE_PROOF_OVERFULL = 4u,
    /* Document-wide, said of the first story: the document has a problem, in its texts or of its
     * meaning (a duplicate label, a missing reference target), whatever stands in for it. */
    LITRYN_NATIVE_PROOF_PROBLEM = 8u
};

typedef struct litryn_native_preflight
{
    size_t pages, stories, blocked;
    /* One per story, owned by the report: litryn_native_preflight_release frees them. */
    unsigned *flags;
    litryn_allocator allocator;
} litryn_native_preflight;

/* Why content sits where it does, from what composition recorded: never a guess from
 * final geometry. Detached copied facts in story order; no authority, shaping or
 * evaluation. Bounded by published lines. */
typedef enum litryn_native_explanation_kind
{
    LITRYN_NATIVE_EXPLAIN_KEEP, /* reason: 1 keep-with-next, 2 orphans, 3 widows, 4 keep-together.
                                 */
    LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE, /* reason: 1 column, 2 frame, 3 page, 4 left, 5 right. */
    LITRYN_NATIVE_EXPLAIN_REGION_FULL,  /* The preceding region had no room for this line. */
    LITRYN_NATIVE_EXPLAIN_OVERSET       /* reason: litryn_native_overset_reason. */
} litryn_native_explanation_kind;

typedef enum litryn_native_overset_reason
{
    LITRYN_NATIVE_OVERSET_RAN_OUT,     /* The story's regions ended and it has no flow. */
    LITRYN_NATIVE_OVERSET_LINE_TALLER, /* A line fits no region of its flow. */
    LITRYN_NATIVE_OVERSET_FLOW_LIMIT   /* The flow reached the most pages a page number counts. */
} litryn_native_overset_reason;

typedef struct litryn_native_explanation
{
    litryn_native_explanation_kind kind;
    unsigned reason, minimum;
    size_t story, paragraph, line, page; /* line and page are SIZE_MAX when unplaced. */
    size_t source, length;               /* The paragraph's own authored bytes. */
    size_t cause_source, cause_length;   /* Keep: the paragraph whose constraint failed. */
} litryn_native_explanation;

#endif
