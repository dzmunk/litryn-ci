#ifndef LITRYN_DISCRETIONARY_CERTIFICATE_H
#define LITRYN_DISCRETIONARY_CERTIFICATE_H
#include "line_discretionary.h"

/* Interactive search only. Candidate-invariant facts; no physical start, floor
 * or incoming patch is exposed. Ordinary policy remains exact/final authority. */
typedef struct litryn_discretionary_intrinsic_request
{
    size_t paragraph, boundary, trigger_start, trigger_length;
    litryn_line_discretionary_trigger trigger;
    bool has_word_context;
    size_t word_start, word_length;
    const litryn_typesetting_view *text;
    const unsigned char *logical_utf8;
    size_t logical_length;
    const litryn_typesetting_run *left_run, *right_run;
    const char *left_language, *right_language;
} litryn_discretionary_intrinsic_request;

typedef enum litryn_discretionary_certification
{
    LITRYN_DISCRETIONARY_UNCERTIFIED = 0,
    LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE,
    LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM
} litryn_discretionary_certification;

typedef struct litryn_discretionary_intrinsic_certificate
{
    litryn_discretionary_certification kind;
    litryn_line_discretionary_transform transform;
    /* Independent promise for admissible incoming-prefix floors strictly before
     * the prepared LEFT splice (trigger_start for certified unavailable). */
    bool bounded_floor_valid;
} litryn_discretionary_intrinsic_certificate;

/* Certifies successful ordinary-policy availability/identical transform for every
 * covered no-prefix request in the mandatory segment with physical start strictly
 * before the prepared LEFT splice. For unavailable, the strict bound is trigger_start.
 * bounded_floor_valid independently extends that same success/availability/bytes
 * promise to admissible incoming-prefix floors strictly before that splice. It is
 * never inferred from the no-prefix certificate. Uncertified requests remain exact. Transform bytes
 * are borrowed through immediate copy after callback return, before any further callback; no
 * pointer survives. Operational errors are fatal. Selected reuse verifies ordinary policy values.
 */
typedef litryn_result (*litryn_discretionary_intrinsic_policy_fn)(
    void *user, const litryn_discretionary_intrinsic_request *,
    litryn_discretionary_intrinsic_certificate *);
#endif
