#ifndef LITRYN_LINEBREAK_H
#define LITRYN_LINEBREAK_H

#include "line_dictionary.h"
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

/* An opportunity with every number the analysis's: what the accessors below return. */
typedef struct litryn_linebreak_opportunity
{
    size_t paragraph, logical_boundary; /* Global itemization UTF-8 byte boundary. */
    litryn_linebreak_kind kind;
    litryn_linebreak_shape_safety safety;
    bool uax_mandatory; /* Backend MUSTBREAK, independently of terminal promotion. */
    size_t separator_start, separator_length; /* Actual forced scalar sequence; zero if absent. */
    bool hard_break, terminal; /* Both true when a trailing HardBreak ends the Paragraph. */
    /* Offsets within its paragraph: one past the last mandatory opportunity at or before this
     * one (zero if none), and the first opportunity at or after it with a separator
     * (opportunity_count if none), so a boundary's admission reads no other opportunity. */
    size_t mandatory_through, separator_from;
} litryn_linebreak_opportunity;

/* An opportunity as its paragraph's chunk holds it: its boundary counts from the paragraph's
 * logical start, its separator ends at its boundary (so starts separator_length before it, at
 * the boundary when there is none), and its paragraph is the one holding it. */
typedef struct litryn_linebreak_record
{
    size_t logical_boundary, separator_length, mandatory_through, separator_from;
    litryn_linebreak_kind kind;
    litryn_linebreak_shape_safety safety;
    bool uax_mandatory, hard_break, terminal;
} litryn_linebreak_record;

/* One paragraph's opportunities: immutable and reference counted, so that every analysis
 * keeping the paragraph holds the same chunk. Made with the allocator of the analysis that
 * found them, which must outlive every analysis holding it. */
typedef struct litryn_linebreak_chunk
{
    litryn_allocator allocator;
    size_t references, count;
    litryn_linebreak_record records[];
} litryn_linebreak_chunk;

/* Another holder of a chunk (NULL: none), and one gone: the last frees it. */
void litryn_linebreak_chunk_hold(const litryn_linebreak_chunk *);
void litryn_linebreak_chunk_let_go(const litryn_linebreak_chunk *);

/* A paragraph of the analysis: its chunk, and the bases that make its records the analysis's
 * (its logical start, and the number of its first opportunity: the count of those before it). */
typedef struct litryn_linebreak_paragraph
{
    size_t input_paragraph, logical_start, logical_length;
    size_t first_opportunity, opportunity_count;
    const litryn_linebreak_chunk *chunk;
} litryn_linebreak_paragraph;

/* A run of text in a script whose words are found by a dictionary (line_dictionary.h) that its
 * pack, absent from the release or not to be had, could not divide: it breaks only where
 * UAX #14 says, as at its spaces. */
typedef struct litryn_linebreak_undivided
{
    size_t paragraph, logical_start, logical_end;
    const char *pack; /* Static: litryn_line_dictionary_pack's stem for the run's script. */
} litryn_linebreak_undivided;

/* The release's word lists (docs/TEXT_COMPOSITION.md "Dictionary line breaking"), asked for by a
 * script's pack stem each time a paragraph has a run of that script: *out the dictionary, or NULL
 * when the release has none or it cannot be had. A refusal fails the analysis. The source answers
 * alike while a result built with it may be kept (a host's retry of unavailable packs changes the
 * registry's generation, which keys a retained layout). */
typedef struct litryn_linebreak_dictionaries
{
    litryn_result (*get)(void *user, const char *pack, const litryn_line_dictionary **out);
    void *user;
} litryn_linebreak_dictionaries;

typedef struct litryn_linebreak_work
{
    size_t paragraphs, scalars, dependency_boundaries;
    size_t optional, mandatory, egc_restricted, shape_safe, requires_reshape;
    size_t clusters_advanced, peak_temporary_scalars;
    size_t kept_paragraphs;   /* Held from `previous`, not analyzed (nor counted above). */
    size_t dictionary_breaks; /* Opportunities a dictionary added inside its runs. */
    litryn_line_dictionary_work dictionary;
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
    /* Its paragraphs in order: read their opportunities through the accessors below. */
    const litryn_linebreak_paragraph *paragraphs;
    size_t paragraph_count;
    size_t opportunity_count;                    /* Of all its paragraphs. */
    const litryn_linebreak_undivided *undivided; /* In logical order. */
    size_t undivided_count;
} litryn_linebreak_view;

/* Private optional default Unicode-18 UAX #14 analysis, with Litryn EGC restriction.
 * No source access, shaping, line selection, geometry, or visual reordering.
 * Result owns its arrays, holds its paragraphs' chunks and borrows immutable typesetting through
 * destruction
 * (typesetting -> itemization -> typography -> authored must also remain alive).
 * No dependency buffer survives. All allocations use allocator; operational
 * failure leaves the complete *out untouched. Allocator context remains alive
 * through destruction. Views are borrowed and immutable. A run of a script with a word list
 * (Thai, Lao, Khmer, Myanmar) also breaks between the words `dictionaries` finds, when it is
 * given and has that script's list; else the run is recorded undivided. */
litryn_result litryn_linebreak_analyze(litryn_allocator allocator,
                                       const litryn_typesetting_result *typesetting,
                                       const litryn_linebreak_dictionaries *dictionaries,
                                       litryn_linebreak_report *out);
/* The same analysis, keeping what it can of `previous`: an analysis of `typesetting` before the
 * patch `shaped` reports (shaped->work.kept_paragraphs nonzero, `previous` made at
 * shaped->previous_generation of the same result). Its paragraphs the patch kept are held: the
 * result holds their chunks, its bases place them; the others are analyzed. `previous` is only
 * read, and its allocator must outlive the result; anything else analyzes all. */
litryn_result litryn_linebreak_analyze_kept(litryn_allocator allocator,
                                            const litryn_typesetting_result *typesetting,
                                            const litryn_linebreak_dictionaries *dictionaries,
                                            const litryn_typesetting_report *shaped,
                                            const litryn_linebreak_result *previous,
                                            litryn_linebreak_report *out);
void litryn_linebreak_destroy(litryn_linebreak_result *result);
/* Every paragraph and opportunity equal, with every number the analysis's: the check of a kept
 * analysis against a full one. */
bool litryn_linebreak_equal(const litryn_linebreak_result *a, const litryn_linebreak_result *b);
litryn_result litryn_linebreak_get(const litryn_linebreak_result *result,
                                   litryn_linebreak_view *out);

/* Opportunity `i` of paragraph `p` (i < p->opportunity_count). */
static inline litryn_linebreak_opportunity
litryn_linebreak_paragraph_opportunity(const litryn_linebreak_paragraph *p, size_t i)
{
    const litryn_linebreak_record *r = &p->chunk->records[i];
    const size_t boundary = p->logical_start + r->logical_boundary;
    return (litryn_linebreak_opportunity){.paragraph = p->input_paragraph,
                                          .logical_boundary = boundary,
                                          .kind = r->kind,
                                          .safety = r->safety,
                                          .uax_mandatory = r->uax_mandatory,
                                          .separator_start = boundary - r->separator_length,
                                          .separator_length = r->separator_length,
                                          .hard_break = r->hard_break,
                                          .terminal = r->terminal,
                                          .mandatory_through = r->mandatory_through,
                                          .separator_from = r->separator_from};
}

/* The paragraph holding opportunity `i` (< v->opportunity_count). *at is a paragraph cursor
 * (start it at zero, or at any paragraph): read at it or the next in a step, else found by a
 * binary search, and left at the answer. */
static inline size_t litryn_linebreak_paragraph_of(const litryn_linebreak_view *v, size_t *at,
                                                   size_t i)
{
    const litryn_linebreak_paragraph *p = v->paragraphs;
    size_t k = *at;
    if (k < v->paragraph_count && i >= p[k].first_opportunity)
    {
        if (i - p[k].first_opportunity < p[k].opportunity_count)
        {
            return k;
        }
        if (k + 1 < v->paragraph_count &&
            i - p[k + 1].first_opportunity < p[k + 1].opportunity_count)
        {
            *at = k + 1;
            return k + 1;
        }
    }
    /* The last paragraph starting at or before i holds it (an empty one starts where the next
     * does). */
    size_t lo = 0;
    size_t hi = v->paragraph_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (p[mid].first_opportunity <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    *at = lo;
    return lo;
}

/* Opportunity `i` of the analysis (< v->opportunity_count); *at as litryn_linebreak_paragraph_of.
 */
static inline litryn_linebreak_opportunity
litryn_linebreak_opportunity_at(const litryn_linebreak_view *v, size_t *at, size_t i)
{
    const litryn_linebreak_paragraph *p = &v->paragraphs[litryn_linebreak_paragraph_of(v, at, i)];
    return litryn_linebreak_paragraph_opportunity(p, i - p->first_opportunity);
}

#endif
