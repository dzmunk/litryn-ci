#ifndef LITRYN_HYPHENATION_H
#define LITRYN_HYPHENATION_H

#include "linebreak.h"

typedef struct litryn_hyphenation_provider_request
{
    size_t paragraph, logical_start, logical_length;
    const char *language;
    size_t language_length;
    const unsigned char *utf8; /* The span's bytes, logical_length from logical_start. */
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
    const litryn_typesetting_report *shaped; /* Of a result whose line breaks are filled. */
    litryn_hyphenation_provider_fn provider; /* Required; unavailable is a provider result. */
    void *provider_user;
    /* What the provider reads of a paragraph besides its text and languages, exactly (such as
     * whether its policy hyphenates), what that reads besides the paragraph's own settings, and
     * another number once patterns that were unavailable may be had
     * (litryn_paragraph_result_stage). */
    litryn_u64 (*key)(void *provider_user, size_t paragraph);
    litryn_u64 shared, tables;
    /* Optional: the text's changes, made one with the paragraphs whose candidates are others
     * (litryn_paragraphs_fill), and whether each paragraph's are those of a discovery of its own,
     * which that costs. */
    litryn_vector *changes;
    bool *verified;
} litryn_hyphenation_request;

/* A candidate where its paragraph stands now. */
typedef struct litryn_hyphenation_candidate
{
    size_t word_start, word_length, logical_boundary;
} litryn_hyphenation_candidate;

/* As a row's result holds it (LITRYN_PARAGRAPH_HYPHENS), offsets from the row's start. The result
 * lacks the stretches of one language whose patterns were unavailable. */
typedef struct litryn_hyphenation_record
{
    litryn_u32 boundary, word_start, word_length;
} litryn_hyphenation_record;

typedef struct litryn_hyphenation_work
{
    size_t spans, hard_breaks, graphemes, language_comparisons;
    size_t provider_calls, unavailable_spans, emissions, candidates, base_duplicates;
    size_t validation_failures, peak_emissions, egc_lookup_steps, base_breaks_advanced;
    litryn_stage_count filled; /* litryn_paragraphs_fill's; what it kept is counted in none. */
} litryn_hyphenation_work;

typedef enum litryn_hyphenation_outcome
{
    LITRYN_HYPHENATION_READY = 0,
    LITRYN_HYPHENATION_INVALID_PROVIDER_OUTPUT
} litryn_hyphenation_outcome;

typedef struct litryn_hyphenation_report
{
    litryn_hyphenation_outcome outcome;
    size_t paragraph, word_start, word_length, logical_boundary; /* SIZE_MAX on READY. */
    litryn_hyphenation_work work;
} litryn_hyphenation_report;

/* Discovers the candidates of the rows that have none, or that were made under another key than
 * their paragraph's; no word goes on from one row into the next (litryn_shape_apart). Empty
 * Paragraphs and HardBreaks produce no spans or calls, and an available span may give no
 * candidate. No glyph or display transformation, and no line selection. An operational failure
 * leaves the shaping and *out as they were, and a semantic refusal the shaping; one of the check
 * `verified` asks for comes once the shaping is filled, and leaves *out. */
litryn_result litryn_hyphenation_fill(const litryn_hyphenation_request *request,
                                      litryn_hyphenation_report *out);

/* Reads the candidates of paragraph i in order, none where they are not filled, from the first
 * whose boundary is `byte`, at most the paragraph's end, or later; and the next one, false where
 * the paragraph has no more. */
static inline litryn_row_records litryn_hyphenation_from(const litryn_typesetting_view *v, size_t i,
                                                         size_t byte)
{
    return litryn_row_records_from(v, LITRYN_PARAGRAPH_HYPHENS, i, byte);
}

bool litryn_hyphenation_next(litryn_row_records *, litryn_hyphenation_candidate *out);

/* The one a row's record tells of, the row's first byte at `start`. */
static inline litryn_hyphenation_candidate litryn_hyphenation_of(const litryn_hyphenation_record *r,
                                                                 size_t start)
{
    return (litryn_hyphenation_candidate){.word_start = start + r->word_start,
                                          .word_length = r->word_length,
                                          .logical_boundary = start + r->boundary};
}
#endif
