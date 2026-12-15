#ifndef LITRYN_HYPHENATION_H
#define LITRYN_HYPHENATION_H

#include "linebreak.h"

typedef struct litryn_hyphenation_provider_request
{
    size_t paragraph, logical_start, logical_length;
    const char *language;
    size_t language_length;
    const unsigned char *utf8; /* Whole immutable itemization buffer; global byte coordinates. */
    size_t utf8_length;
    const litryn_typesetting_view *typesetting; /* Operation-only view; restrict work to span. */
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count;
} litryn_hyphenation_provider_request;

/* Synchronous values, never source offsets. Words must be nonoverlapping and
 * ordered; candidates for an identical word must be strictly increasing.
 * All three positions must be stored EGC boundaries within this request's span.
 * Emit operational errors are latched even if the provider ignores them.
 * Invalid semantic output is latched separately; emit returns OK in that case. */
typedef litryn_result (*litryn_hyphenation_emit_fn)(void *sink, size_t word_start,
                                                    size_t word_length, size_t boundary);
/* available=false is normal only with zero emissions (including duplicates).
 * Provider owns word recognition, case policy, minima, exceptions and compounds.
 * No callback, request, sink or array pointer may be retained; inputs stay immutable.
 * Do not reenter/mutate the active operation. An independent operation has no global state. */
typedef litryn_result (*litryn_hyphenation_provider_fn)(
    void *user, const litryn_hyphenation_provider_request *request, litryn_hyphenation_emit_fn emit,
    void *sink, bool *available);

typedef struct litryn_hyphenation_request
{
    const litryn_linebreak_result *linebreak;
    litryn_hyphenation_provider_fn provider; /* Required; unavailable is a provider result. */
    void *provider_user;
    /* Optional, one per paragraph: everything the provider reads of a paragraph besides its text
     * and languages, exactly (such as whether its policy hyphenates). With `previous`, a
     * discovery of the same retained shaping before the patch `shaped` reports, the paragraphs
     * the patch kept whose key is unchanged are copied from it, renumbered, not discovered again.
     * `previous` is only read. */
    const litryn_u64 *paragraph_keys;
    size_t paragraph_key_count;
    const litryn_typesetting_report *shaped;
    const struct litryn_hyphenation_result *previous;
} litryn_hyphenation_request;

typedef struct litryn_hyphenation_span
{
    size_t paragraph, logical_start, logical_length;
    litryn_typography_text language; /* Borrowed typography string pool, first equal supplier. */
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count;
    bool available;
    size_t first_candidate, candidate_count;
} litryn_hyphenation_span;

typedef struct litryn_hyphenation_candidate
{
    size_t paragraph, span, word_start, word_length, logical_boundary;
} litryn_hyphenation_candidate;

typedef struct litryn_hyphenation_work
{
    size_t paragraphs, spans, hard_breaks, graphemes, language_comparisons;
    size_t provider_calls, unavailable_spans, emissions, candidates, base_duplicates;
    size_t validation_failures, peak_emissions, egc_lookup_steps, base_breaks_advanced;
    size_t kept_paragraphs; /* Copied from `previous` (counted in paragraphs only). */
    /* Of `shaped`'s front and back, how many from each end are among them: their candidates are the
     * last ones too. */
    size_t front, back;
} litryn_hyphenation_work;

typedef enum litryn_hyphenation_outcome
{
    LITRYN_HYPHENATION_READY = 0,
    LITRYN_HYPHENATION_INVALID_PROVIDER_OUTPUT
} litryn_hyphenation_outcome;

typedef struct litryn_hyphenation_result litryn_hyphenation_result;

typedef struct litryn_hyphenation_report
{
    litryn_hyphenation_outcome outcome;
    litryn_hyphenation_result *result;
    size_t paragraph, span, word_start, word_length, logical_boundary; /* SIZE_MAX on READY. */
    litryn_hyphenation_work work;
} litryn_hyphenation_report;

typedef struct litryn_hyphenation_view
{
    const litryn_linebreak_result *linebreak;
    const litryn_hyphenation_span *spans;
    size_t span_count;
    const litryn_hyphenation_candidate *candidates;
    size_t candidate_count;
} litryn_hyphenation_view;

/* Owns only spans/candidates, borrowing linebreak -> typesetting -> itemization
 * -> typography -> authored through destruction. No source/CST lifetime required.
 * Empty Paragraphs and HardBreaks produce no spans/calls. Available spans may
 * publish zero candidates. No glyph/display transformation or line selection.
 * Operational failure preserves *out; semantic refusal publishes result=NULL.
 * Allocator context must survive through destruction. */
litryn_result litryn_hyphenation_discover(litryn_allocator allocator,
                                          const litryn_hyphenation_request *request,
                                          litryn_hyphenation_report *out);
void litryn_hyphenation_destroy(litryn_hyphenation_result *result);
/* Every span and candidate equal: the check of a kept discovery against a full one. */
bool litryn_hyphenation_equal(const litryn_hyphenation_result *a,
                              const litryn_hyphenation_result *b);
litryn_result litryn_hyphenation_get(const litryn_hyphenation_result *result,
                                     litryn_hyphenation_view *out);
#endif
