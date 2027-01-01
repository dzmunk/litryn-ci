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

/* An opportunity where its paragraph stands now: what the readers below return. */
typedef struct litryn_linebreak_opportunity
{
    size_t logical_boundary; /* An itemization's UTF-8 byte boundary. */
    litryn_linebreak_kind kind;
    litryn_linebreak_shape_safety safety;
    size_t visible_end;        /* The boundary before the hard break, else logical_boundary. */
    bool hard_break, terminal; /* Both true when a trailing HardBreak ends the Paragraph. */
} litryn_linebreak_opportunity;

/* As a row's result holds it (LITRYN_PARAGRAPH_BREAKS), the boundary from the row's start: after
 * the row's text, the next row's first character is read for it. A hard break is one LF in the
 * itemization, whatever its source spelling. */
typedef struct litryn_linebreak_record
{
    litryn_u32 boundary;
    unsigned char kind, safety, hard_break, terminal;
} litryn_linebreak_record;

/* What a row's result is marked with (litryn_paragraph_marks): a break in it is at a soft hyphen
 * (U+00AD), is a hard one before its paragraph's end, or requires reshaping. */
typedef enum litryn_linebreak_mark
{
    LITRYN_LINEBREAK_AUTHORED = 1u << (LITRYN_PARAGRAPH_MARKS - 3),
    LITRYN_LINEBREAK_FORCED = 1u << (LITRYN_PARAGRAPH_MARKS - 2),
    LITRYN_LINEBREAK_UNSAFE = 1u << (LITRYN_PARAGRAPH_MARKS - 1)
} litryn_linebreak_mark;

/* The release's word lists (docs/TEXT_COMPOSITION.md "Dictionary line breaking"), asked for by a
 * script's pack stem each time a paragraph has a run of that script: *out the dictionary, or NULL
 * when the release has none or it cannot be had. A refusal fails the analysis. The source answers
 * alike while its generation is the same; a host's retry of unavailable packs changes it. */
typedef struct litryn_linebreak_dictionaries
{
    litryn_result (*get)(void *user, const char *pack, const litryn_line_dictionary **out);
    void *user;
    litryn_u64 generation;
} litryn_linebreak_dictionaries;

typedef struct litryn_linebreak_work
{
    size_t scalars, dependency_boundaries; /* Those of a row made, and the one after it. */
    size_t optional, mandatory, egc_restricted, shape_safe, requires_reshape;
    size_t clusters_advanced, peak_temporary_scalars;
    litryn_stage_count filled; /* litryn_paragraphs_fill's; what it kept is counted in none. */
    size_t dictionary_breaks;  /* Opportunities a dictionary added inside its runs. */
    litryn_line_dictionary_work dictionary;
} litryn_linebreak_work;

/* Optional default Unicode-18 UAX #14 analysis of the rows of `shaped->result` that have none, with
 * Litryn EGC restriction. No source access, shaping, line selection, geometry, or visual
 * reordering, and no dependency buffer survives. A run of a script with a word list (Thai, Lao,
 * Khmer, Myanmar) also breaks between the words `dictionaries` finds, when it is given and has that
 * script's list. Otherwise its row's result names the run as lacking its list
 * (litryn_paragraph_lacked): it breaks only where UAX #14 says, as at its spaces, and is analysed
 * again once the dictionaries' generation is another: with `changes`, the paragraphs that then
 * break elsewhere are made one change with them (litryn_paragraphs_fill). A failure leaves the
 * shaping and *work as they were. With `verified` every row is then analysed afresh and compared,
 * *verified false where one differs; a failure of that leaves *work, the shaping filled. */
litryn_result litryn_linebreak_fill(const litryn_typesetting_report *shaped,
                                    const litryn_linebreak_dictionaries *dictionaries,
                                    litryn_vector *changes, bool *verified,
                                    litryn_linebreak_work *work);

/* Reads the opportunities of paragraph i of a shaping whose breaks are filled, in order, from the
 * first whose boundary is `byte`, at most the paragraph's end, or later. */
static inline litryn_row_records litryn_linebreak_from(const litryn_typesetting_view *v, size_t i,
                                                       size_t byte)
{
    return litryn_row_records_from(v, LITRYN_PARAGRAPH_BREAKS, i, byte);
}

/* The one a row's record tells of, the row's first byte at `start`. */
static inline litryn_linebreak_opportunity litryn_linebreak_of(const litryn_linebreak_record *r,
                                                               size_t start)
{
    const size_t boundary = start + r->boundary;
    return (litryn_linebreak_opportunity){.logical_boundary = boundary,
                                          .kind = (litryn_linebreak_kind)r->kind,
                                          .safety = (litryn_linebreak_shape_safety)r->safety,
                                          .visible_end = boundary - r->hard_break,
                                          .hard_break = r->hard_break != 0,
                                          .terminal = r->terminal != 0};
}

/* The next one; false where the paragraph has no more. */
bool litryn_linebreak_next(litryn_row_records *, litryn_linebreak_opportunity *out);

/* The one of paragraph i whose boundary is `byte`; false for none. */
bool litryn_linebreak_at(const litryn_typesetting_view *, size_t i, size_t byte,
                         litryn_linebreak_opportunity *out);

#endif
