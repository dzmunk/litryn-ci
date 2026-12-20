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
     * the patch kept whose key is unchanged are held from it (their chunks), not discovered
     * again. `previous` is only read, and its allocator must outlive the result. */
    const litryn_u64 *paragraph_keys;
    size_t paragraph_key_count;
    const litryn_typesetting_report *shaped;
    const struct litryn_hyphenation_result *previous;
} litryn_hyphenation_request;

/* A span and a candidate with every number the discovery's: what the accessors below return. A
 * span's language is its first scalar's (litryn_hyphenation_span_language). */
typedef struct litryn_hyphenation_span
{
    size_t paragraph, logical_start, logical_length;
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count;
    bool available;
    size_t first_candidate, candidate_count;
} litryn_hyphenation_span;

typedef struct litryn_hyphenation_candidate
{
    size_t paragraph, span, word_start, word_length, logical_boundary;
} litryn_hyphenation_candidate;

/* A span and a candidate as their paragraph's chunk holds them: logical offsets from the
 * paragraph's logical start, scalars and graphemes from its first, spans and candidates from its
 * first; the paragraph is the one holding them. */
typedef struct litryn_hyphenation_span_record
{
    size_t logical_start, logical_length, first_scalar, scalar_count;
    size_t first_grapheme, grapheme_count, first_candidate, candidate_count;
    bool available;
} litryn_hyphenation_span_record;

typedef struct litryn_hyphenation_candidate_record
{
    size_t span, word_start, word_length, logical_boundary;
} litryn_hyphenation_candidate_record;

/* One paragraph's spans and candidates: immutable and reference counted, so that every discovery
 * keeping the paragraph holds the same chunk. Made with the allocator of the discovery that found
 * them, which must outlive every discovery holding it. */
typedef struct litryn_hyphenation_chunk
{
    litryn_allocator allocator;
    size_t references, bytes;
    const litryn_hyphenation_span_record *spans;
    const litryn_hyphenation_candidate_record *candidates;
} litryn_hyphenation_chunk;

/* Another holder of a chunk (NULL: none), and one gone: the last frees it. */
void litryn_hyphenation_chunk_hold(const litryn_hyphenation_chunk *);
void litryn_hyphenation_chunk_let_go(const litryn_hyphenation_chunk *);

/* A paragraph of the discovery: its chunk (NULL when it has no span), its key, and the bases that
 * make its records the discovery's: its index, logical start, first scalar and grapheme, and the
 * numbers of its first span and candidate (the counts of those before it). Its scalar and
 * grapheme counts and logical length are those its chunk was made for. */
typedef struct litryn_hyphenation_paragraph
{
    const litryn_hyphenation_chunk *chunk;
    litryn_u64 key;
    size_t paragraph, logical_start, logical_length;
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count;
    size_t first_span, span_count, first_candidate, candidate_count;
} litryn_hyphenation_paragraph;

typedef struct litryn_hyphenation_work
{
    size_t paragraphs, spans, hard_breaks, graphemes, language_comparisons;
    size_t provider_calls, unavailable_spans, emissions, candidates, base_duplicates;
    size_t validation_failures, peak_emissions, egc_lookup_steps, base_breaks_advanced;
    size_t kept_paragraphs; /* Held from `previous` (counted in paragraphs only). */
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
    /* When it kept paragraphs of `previous`: as `shaped` states its changes (paragraph numbers of
     * its `was`), the runs of paragraphs it did not keep, the shaping's runs and the paragraphs
     * whose provider key changed; every other paragraph's candidates are the last ones. The
     * result's until it is destroyed. */
    const litryn_edit_range *changes;
    size_t change_count, was;
} litryn_hyphenation_report;

typedef struct litryn_hyphenation_view
{
    const litryn_linebreak_result *linebreak;
    /* Its paragraphs in order, one per shaped paragraph: read their spans and candidates through
     * the accessors below. */
    const litryn_hyphenation_paragraph *paragraphs;
    size_t paragraph_count;
    size_t span_count, candidate_count; /* Of all its paragraphs. */
} litryn_hyphenation_view;

/* Owns its paragraphs and holds their chunks, borrowing linebreak -> typesetting -> itemization
 * -> typography -> authored through destruction. No source/CST lifetime required.
 * Empty Paragraphs and HardBreaks produce no spans/calls. Available spans may
 * publish zero candidates. No glyph/display transformation or line selection.
 * Operational failure preserves *out; semantic refusal publishes result=NULL.
 * Allocator context must survive through destruction. */
litryn_result litryn_hyphenation_discover(litryn_allocator allocator,
                                          const litryn_hyphenation_request *request,
                                          litryn_hyphenation_report *out);
void litryn_hyphenation_destroy(litryn_hyphenation_result *result);
/* Every paragraph, span (its language too) and candidate equal, with every number the
 * discovery's: the check of a kept discovery against a full one. */
bool litryn_hyphenation_equal(const litryn_hyphenation_result *a,
                              const litryn_hyphenation_result *b);
litryn_result litryn_hyphenation_get(const litryn_hyphenation_result *result,
                                     litryn_hyphenation_view *out);
/* A span's language: its first scalar's item's, in the typography string pool of the itemization
 * the discovery's shaping was made from. */
litryn_result litryn_hyphenation_span_language(const litryn_hyphenation_view *view,
                                               const litryn_hyphenation_span *span,
                                               litryn_typography_text *out);

/* Span `i` and candidate `i` of paragraph `p` (i below its counts). */
static inline litryn_hyphenation_span
litryn_hyphenation_paragraph_span(const litryn_hyphenation_paragraph *p, size_t i)
{
    const litryn_hyphenation_span_record *r = &p->chunk->spans[i];
    return (litryn_hyphenation_span){.paragraph = p->paragraph,
                                     .logical_start = p->logical_start + r->logical_start,
                                     .logical_length = r->logical_length,
                                     .first_scalar = p->first_scalar + r->first_scalar,
                                     .scalar_count = r->scalar_count,
                                     .first_grapheme = p->first_grapheme + r->first_grapheme,
                                     .grapheme_count = r->grapheme_count,
                                     .available = r->available,
                                     .first_candidate = p->first_candidate + r->first_candidate,
                                     .candidate_count = r->candidate_count};
}

static inline litryn_hyphenation_candidate
litryn_hyphenation_paragraph_candidate(const litryn_hyphenation_paragraph *p, size_t i)
{
    const litryn_hyphenation_candidate_record *r = &p->chunk->candidates[i];
    return (litryn_hyphenation_candidate){.paragraph = p->paragraph,
                                          .span = p->first_span + r->span,
                                          .word_start = p->logical_start + r->word_start,
                                          .word_length = r->word_length,
                                          .logical_boundary =
                                              p->logical_start + r->logical_boundary};
}

/* The first candidate of paragraph `paragraph`, or candidate_count past the last paragraph. */
static inline size_t litryn_hyphenation_first_candidate(const litryn_hyphenation_view *v,
                                                        size_t paragraph)
{
    return paragraph < v->paragraph_count ? v->paragraphs[paragraph].first_candidate
                                          : v->candidate_count;
}

/* How many candidates from number `from` on are paragraph `paragraph`'s: zero unless `from` is
 * one of them. */
static inline size_t litryn_hyphenation_candidates_from(const litryn_hyphenation_view *v,
                                                        size_t paragraph, size_t from)
{
    if (paragraph >= v->paragraph_count)
    {
        return 0;
    }
    const litryn_hyphenation_paragraph *p = &v->paragraphs[paragraph];
    return from >= p->first_candidate && from - p->first_candidate < p->candidate_count
               ? p->first_candidate + p->candidate_count - from
               : 0;
}

/* The paragraph holding span (spans true) or candidate `i`, below its count. *at is a paragraph
 * cursor (start it at zero, or at any paragraph): read at it or the next in a step, else found by
 * a binary search, and left at the answer. */
static inline size_t litryn_hyphenation_paragraph_of(const litryn_hyphenation_view *v, size_t *at,
                                                     size_t i, bool spans)
{
#define LITRYN_HYPHENATION_FIRST(k) \
    (spans ? v->paragraphs[k].first_span : v->paragraphs[k].first_candidate)
#define LITRYN_HYPHENATION_COUNT(k) \
    (spans ? v->paragraphs[k].span_count : v->paragraphs[k].candidate_count)
    size_t k = *at;
    if (k < v->paragraph_count && i >= LITRYN_HYPHENATION_FIRST(k))
    {
        if (i - LITRYN_HYPHENATION_FIRST(k) < LITRYN_HYPHENATION_COUNT(k))
        {
            return k;
        }
        if (k + 1 < v->paragraph_count &&
            i - LITRYN_HYPHENATION_FIRST(k + 1) < LITRYN_HYPHENATION_COUNT(k + 1))
        {
            *at = k + 1;
            return k + 1;
        }
    }
    /* The last paragraph starting at or before i holds it (one with none starts where the next
     * does). */
    size_t lo = 0;
    size_t hi = v->paragraph_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (LITRYN_HYPHENATION_FIRST(mid) <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
#undef LITRYN_HYPHENATION_FIRST
#undef LITRYN_HYPHENATION_COUNT
    *at = lo;
    return lo;
}

/* Span `i` and candidate `i` of the discovery; *at as litryn_hyphenation_paragraph_of. */
static inline litryn_hyphenation_span litryn_hyphenation_span_at(const litryn_hyphenation_view *v,
                                                                 size_t *at, size_t i)
{
    const litryn_hyphenation_paragraph *p =
        &v->paragraphs[litryn_hyphenation_paragraph_of(v, at, i, true)];
    return litryn_hyphenation_paragraph_span(p, i - p->first_span);
}

static inline litryn_hyphenation_candidate
litryn_hyphenation_candidate_at(const litryn_hyphenation_view *v, size_t *at, size_t i)
{
    const litryn_hyphenation_paragraph *p =
        &v->paragraphs[litryn_hyphenation_paragraph_of(v, at, i, false)];
    return litryn_hyphenation_paragraph_candidate(p, i - p->first_candidate);
}
#endif
