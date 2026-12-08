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

typedef struct litryn_linebreak_paragraph
{
    size_t input_paragraph, logical_start, logical_length;
    size_t first_opportunity, opportunity_count;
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
    size_t kept_paragraphs;   /* Copied from `previous`, not analyzed (nor counted above). */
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
    const litryn_linebreak_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_linebreak_opportunity *opportunities;
    size_t opportunity_count;
    const litryn_linebreak_undivided *undivided; /* In logical order. */
    size_t undivided_count;
} litryn_linebreak_view;

/* Private optional default Unicode-18 UAX #14 analysis, with Litryn EGC restriction.
 * No source access, shaping, line selection, geometry, or visual reordering.
 * Result owns its arrays and borrows immutable typesetting through destruction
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
 * shaped->previous_generation of the same result). Its paragraphs the patch kept are copied and
 * renumbered; the others are analyzed. `previous` is only read; anything else analyzes all. */
litryn_result litryn_linebreak_analyze_kept(litryn_allocator allocator,
                                            const litryn_typesetting_result *typesetting,
                                            const litryn_linebreak_dictionaries *dictionaries,
                                            const litryn_typesetting_report *shaped,
                                            const litryn_linebreak_result *previous,
                                            litryn_linebreak_report *out);
void litryn_linebreak_destroy(litryn_linebreak_result *result);
/* Every record equal: the check of a kept analysis against a full one. */
bool litryn_linebreak_equal(const litryn_linebreak_result *a, const litryn_linebreak_result *b);
litryn_result litryn_linebreak_get(const litryn_linebreak_result *result,
                                   litryn_linebreak_view *out);

#endif
