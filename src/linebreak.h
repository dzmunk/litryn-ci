#ifndef LITRYN_LINEBREAK_H
#define LITRYN_LINEBREAK_H

#include "typesetting.h"

typedef enum litryn_linebreak_kind
{
    LITRYN_LINEBREAK_OPTIONAL = 0,
    LITRYN_LINEBREAK_MANDATORY
} litryn_linebreak_kind;

typedef enum litryn_linebreak_shape_safety
{
    LITRYN_LINEBREAK_SHAPE_SAFE = 0,
    LITRYN_LINEBREAK_REQUIRES_RESHAPE
} litryn_linebreak_shape_safety;

typedef struct litryn_linebreak_opportunity
{
    size_t paragraph, logical_boundary; /* Global itemization UTF-8 byte boundary. */
    litryn_linebreak_kind kind;
    litryn_linebreak_shape_safety safety;
    bool uax_mandatory; /* Backend MUSTBREAK, independently of terminal promotion. */
    size_t separator_start, separator_length; /* Actual forced scalar sequence; zero if absent. */
    bool hard_break, terminal; /* Both true when a trailing HardBreak ends the Paragraph. */
} litryn_linebreak_opportunity;

typedef struct litryn_linebreak_paragraph
{
    size_t input_paragraph, logical_start, logical_length;
    size_t first_opportunity, opportunity_count;
} litryn_linebreak_paragraph;

typedef struct litryn_linebreak_work
{
    size_t paragraphs, scalars, dependency_boundaries;
    size_t optional, mandatory, egc_restricted, shape_safe, requires_reshape;
    size_t clusters_advanced, peak_temporary_scalars;
    size_t kept_paragraphs; /* Copied from `previous`, not analyzed (nor counted above). */
} litryn_linebreak_work;

typedef struct litryn_linebreak_result litryn_linebreak_result;

typedef struct litryn_linebreak_report
{
    litryn_linebreak_result *result;
    litryn_linebreak_work work;
} litryn_linebreak_report;

typedef struct litryn_linebreak_view
{
    const litryn_typesetting_result *typesetting;
    const litryn_linebreak_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_linebreak_opportunity *opportunities;
    size_t opportunity_count;
} litryn_linebreak_view;

/* Private optional default Unicode-18 UAX #14 analysis, with Litryn EGC restriction.
 * No source access, shaping, line selection, geometry, or visual reordering.
 * Result owns its arrays and borrows immutable typesetting through destruction
 * (typesetting -> itemization -> typography -> authored must also remain alive).
 * No dependency buffer survives. All allocations use allocator; operational
 * failure leaves the complete *out untouched. Allocator context remains alive
 * through destruction. Views are borrowed and immutable. */
litryn_result litryn_linebreak_analyze(litryn_allocator allocator,
                                       const litryn_typesetting_result *typesetting,
                                       litryn_linebreak_report *out);
/* The same analysis, keeping what it can of `previous`: an analysis of `typesetting` before the
 * patch `shaped` reports (shaped->work.kept_paragraphs nonzero, `previous` made at
 * shaped->previous_generation of the same result). Its paragraphs the patch kept are copied and
 * renumbered; the others are analyzed. `previous` is only read; anything else analyzes all. */
litryn_result litryn_linebreak_analyze_kept(litryn_allocator allocator,
                                            const litryn_typesetting_result *typesetting,
                                            const litryn_typesetting_report *shaped,
                                            const litryn_linebreak_result *previous,
                                            litryn_linebreak_report *out);
void litryn_linebreak_destroy(litryn_linebreak_result *result);
/* Every record equal: the check of a kept analysis against a full one. */
bool litryn_linebreak_equal(const litryn_linebreak_result *a, const litryn_linebreak_result *b);
litryn_result litryn_linebreak_get(const litryn_linebreak_result *result,
                                   litryn_linebreak_view *out);

#endif
