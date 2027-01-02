#ifndef LITRYN_QUANTITY_H
#define LITRYN_QUANTITY_H

#include "litryn/authored.h"
#include "semantic_flow.h"

/* Private semantic values, not a public style or renderer coordinate ABI.
 * Every coefficient is a reduced fraction with a positive denominator; zero is
 * nonnegative 0/1. Both magnitudes are bounded by UINT64_MAX at every authored
 * node. No floating point, rounding or implicit conversion between value kinds. */
typedef struct litryn_quantity_rational
{
    litryn_u64 numerator;
    litryn_u64 denominator;
    bool negative;
} litryn_quantity_rational;

typedef struct litryn_quantity_length
{
    litryn_quantity_rational absolute; /* Inches. */
    litryn_quantity_rational em;       /* Unresolved font-size coefficient. */
} litryn_quantity_length;

/* Whether two rationals, or two lengths, are the same value: each is reduced, so the same value
 * has the same fields. Field by field, as a record holding them is compared: its padding is never
 * written, so its bytes may differ where every field is equal. */
static inline bool litryn_quantity_rational_same(litryn_quantity_rational a,
                                                 litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

static inline bool litryn_quantity_length_same(litryn_quantity_length a, litryn_quantity_length b)
{
    return litryn_quantity_rational_same(a.absolute, b.absolute) &&
           litryn_quantity_rational_same(a.em, b.em);
}

typedef enum litryn_quantity_kind
{
    LITRYN_QUANTITY_SCALAR = 0,
    LITRYN_QUANTITY_LENGTH,
    LITRYN_QUANTITY_RATIO,
    LITRYN_QUANTITY_ANGLE /* Degrees, counter-clockwise (LANGUAGE §12): `8deg`. */
} litryn_quantity_kind;

typedef struct litryn_quantity
{
    litryn_quantity_kind kind;

    union
    {
        litryn_quantity_rational scalar;
        litryn_quantity_length length;
        litryn_quantity_rational ratio;
        litryn_quantity_rational angle;
    } as;
} litryn_quantity;

typedef enum litryn_quantity_outcome
{
    LITRYN_QUANTITY_EVALUATED = 0,
    LITRYN_QUANTITY_UNKNOWN_UNIT,
    LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED,
    LITRYN_QUANTITY_CONTEXT_REQUIRED,
    LITRYN_QUANTITY_TYPE_ERROR,
    LITRYN_QUANTITY_DIVIDE_BY_ZERO,
    LITRYN_QUANTITY_OVERFLOW,
    LITRYN_QUANTITY_INVALID_VALUE,
    LITRYN_QUANTITY_UNKNOWN_NAME /* A name no shared value in scope declares. */
} litryn_quantity_outcome;

/* Values are exact fractions: a result whose fraction is too long for one is the nearest
 * 1/LITRYN_QUANTITY_FINEST (of an inch, of an em, or of one), the unit text and objects are placed
 * in. What a document writes or works out as a length reaches LITRYN_QUANTITY_LARGEST
 * inches and as many em either way, as an outline does (litryn_quantity_admit), which leaves room
 * for what layout adds up. */
#define LITRYN_QUANTITY_FINEST (UINT64_C(1) << 32)
#define LITRYN_QUANTITY_LARGEST 4096u

/* Checked value operations stage values on refusal. Operational errors leave
 * all outputs unchanged; semantic refusal publishes only the outcome. */
typedef enum litryn_quantity_unit
{
    LITRYN_QUANTITY_PT,
    LITRYN_QUANTITY_PC,
    LITRYN_QUANTITY_INCH,
    LITRYN_QUANTITY_CM,
    LITRYN_QUANTITY_MM,
    LITRYN_QUANTITY_EM,
    LITRYN_QUANTITY_UNIT_RATIO,
    LITRYN_QUANTITY_PERCENT
} litryn_quantity_unit;

bool litryn_quantity_is_valid(litryn_quantity value);
litryn_result litryn_quantity_scalar(litryn_u64 numerator, litryn_u64 denominator, bool sign,
                                     litryn_quantity_outcome *outcome, litryn_quantity *out);
litryn_result litryn_quantity_from_unit(litryn_quantity magnitude, litryn_quantity_unit unit_id,
                                        litryn_quantity_outcome *outcome, litryn_quantity *out);
/* Exact decimal spelling (sign, digits, optional fraction and exponent) with the whole
 * span consumed, using the authored literal decoder. A NULL unit produces Scalar;
 * otherwise a catalog spelling (`pt`, `in`, `em`, `%`, ...) yields what the authored
 * literal with that suffix yields, including factor cancellation a Scalar cannot hold.
 * Malformed spelling is INVALID_VALUE; unit refusals match the authored literal. */
litryn_result litryn_quantity_decimal(const unsigned char *bytes, size_t length,
                                      const unsigned char *unit, size_t unit_length,
                                      litryn_quantity_outcome *outcome, litryn_quantity *out);
litryn_result litryn_quantity_negate(litryn_quantity value, litryn_quantity *out);
/* A valid value whose denominators go no further than LITRYN_QUANTITY_FINEST, the nearest such
 * where one does: what it is multiplied by next then still has an exact fraction. So are an em
 * length's value at a size, and every length below. */
litryn_quantity litryn_quantity_shorten(litryn_quantity value);
/* A valid value as a property takes it: OVERFLOW for a length past LITRYN_QUANTITY_LARGEST. */
litryn_quantity_outcome litryn_quantity_admit(litryn_quantity *value);
litryn_result litryn_quantity_binary(litryn_quantity left, litryn_quantity right,
                                     litryn_authored_operator operation,
                                     litryn_quantity_outcome *outcome, litryn_quantity *out);

typedef struct litryn_quantity_evaluation
{
    litryn_quantity_outcome outcome;
    litryn_quantity value; /* Meaningful only for EVALUATED. */
    /* Borrowed immutable result identity; keep it alive to inspect the handle.
     * No source bytes, cursor, evaluation storage or syntax pointer is retained. */
    const litryn_authored_result *authored;
    litryn_authored_handle expression;
    litryn_authored_origin origin;
    litryn_authored_source_entry source;
    size_t nodes_visited;
    size_t spelling_bytes;
    size_t stack_peak;
    bool contextual_units; /* Any em/percentage literal, even when algebra cancels it. */
} litryn_quantity_evaluation;

/* Uses the existing authored source association: caller-owned SourceId binding,
 * revision and length. Inputs must remain alive and unchanged throughout the call,
 * including allocator callbacks. A SourceId must not be rebound to another source object.
 * Same-revision compaction is allowed. No whole-document validation/traversal.
 * Outcomes describe source semantics; operational errors leave *out unchanged.
 * Traversal uses only caller allocation; all temporary storage dies before return.
 * The first failing operand in authored document order determines the outcome. */
/* Optional operation-local flow allowance charges expression visits, spelling and
 * depth before work. NULL retains the standalone authored evaluator policy. */
litryn_result litryn_quantity_evaluate(litryn_allocator allocator, const litryn_source *source,
                                       litryn_source_id source_id,
                                       const litryn_authored_result *authored,
                                       litryn_authored_handle expression,
                                       litryn_flow_budget *budget, litryn_quantity_evaluation *out);

/* Who supplies a name in an expression. resolve fills *outcome, and on EVALUATED *value and
 * *contextual (whether the value holds em or percent spelling, which the use inherits); an
 * operational error stops evaluation. Evaluation cannot query layout: a resolver only reads
 * values already exact. */
typedef struct litryn_quantity_names
{
    void *user;
    litryn_result (*resolve)(void *user, litryn_authored_handle symbol,
                             litryn_quantity_outcome *outcome, litryn_quantity *value,
                             bool *contextual);
    /* A call as an operand, `\\gutter(2)`: a value function's result, with the same contract as
     * resolve. NULL leaves a call INVALID_VALUE. */
    litryn_result (*call)(void *user, litryn_authored_handle invocation,
                          litryn_quantity_outcome *outcome, litryn_quantity *value,
                          bool *contextual);
} litryn_quantity_names;

/* litryn_quantity_evaluate with names in scope. NULL names leaves any name INVALID_VALUE. */
litryn_result
litryn_quantity_evaluate_named(litryn_allocator allocator, const litryn_source *source,
                               litryn_source_id source_id, const litryn_authored_result *authored,
                               litryn_authored_handle expression,
                               const litryn_quantity_names *names, litryn_flow_budget *budget,
                               litryn_quantity_evaluation *out);

/* Materialize only the em component using an already absolute Length basis.
 * Invalid encodings return INVALID_ARGUMENT. A nonabsolute basis produces
 * CONTEXT_REQUIRED; arithmetic overflow is a semantic outcome. No positivity or
 * typography policy lives here. On a semantic non-success *out_length is untouched;
 * on an operational failure both outputs are untouched. */
litryn_result litryn_quantity_resolve_em(litryn_quantity_length value, litryn_quantity_length basis,
                                         litryn_quantity_outcome *out_outcome,
                                         litryn_quantity_length *out_length);

/* Equality checks type and canonical coefficients, ignoring provenance. It never
 * collapses Ratio into Scalar, even for zero components.
 * Invalid encodings return INVALID_ARGUMENT and leave outputs untouched. */
litryn_result litryn_quantity_equal(litryn_quantity left, litryn_quantity right, bool *out_equal);
/* Whether a Length has canonical coefficients: the check equality applies, done once. */
bool litryn_quantity_length_valid(litryn_quantity_length value);

typedef struct litryn_quantity_order
{
    litryn_quantity_outcome outcome;
    int order; /* -1, 0, +1; meaningful only for EVALUATED. */
} litryn_quantity_order;

/* Different kinds produce TYPE_ERROR. Ordering unresolved Length values
 * requires matching em coefficients, otherwise CONTEXT_REQUIRED. No
 * positivity/default geometry assumptions are made. This is not context resolution. */
litryn_result litryn_quantity_compare(litryn_quantity left, litryn_quantity right,
                                      litryn_quantity_order *out);

#endif
