#ifndef LITRYN_LABEL_DIGITS_H
#define LITRYN_LABEL_DIGITS_H
#include "litryn/vector.h"
#include "text_chunk.h"

/* A number the document gives looks as the same one typed there does. So its text may hold a 0 for
 * a digit read where it is shown (litryn_text_digits) only where that digit is set as the 0 is, by
 * another glyph alone, or in a list's marker by another one in its own place; any other the text
 * holds itself. Which those are, whatever number stands at a place, a digit d of a run of them: one
 * that is never set so (`always`), one beside another it is spaced or drawn with (bit d of after[c]
 * for a d after a c), and one its run begins or ends with, beside what else stands there. */
typedef struct litryn_label_digits
{
    litryn_u16 after[10];
    litryn_u16 first, last, always;
} litryn_label_digits;

#define LITRYN_LABEL_DIGITS_ALL ((litryn_u16)0x3ff)

static inline bool litryn_label_digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

/* Every digit held by the text itself. */
static inline void litryn_label_digits_hold(litryn_label_digits *own)
{
    own->always = LITRYN_LABEL_DIGITS_ALL;
}

/* What two runs of one label hold, for both. */
static inline void litryn_label_digits_join(litryn_label_digits *own,
                                            const litryn_label_digits *other)
{
    for (size_t d = 0; d < 10; ++d)
    {
        own->after[d] |= other->after[d];
    }
    own->first |= other->first;
    own->last |= other->last;
    own->always |= other->always;
}

/* The digits of a label's `length` bytes, each marked as its text holds it: one read where the text
 * is shown as a 0, and one the text holds itself by its high bit. */
static inline void litryn_label_digits_mark(const litryn_label_digits *own, unsigned char *bytes,
                                            size_t length)
{
    unsigned char before = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = bytes[i];
        const unsigned char after = i + 1 < length ? bytes[i + 1] : 0;
        if (litryn_label_digit(c))
        {
            const unsigned d = c - '0';
            const unsigned beside =
                own->always | (litryn_label_digit(before) ? own->after[before - '0'] : own->first) |
                (litryn_label_digit(after) ? 0u : own->last);
            const bool held = (beside >> d & 1u) ||
                              (litryn_label_digit(after) && (own->after[d] >> (after - '0') & 1u));
            bytes[i] = held ? (unsigned char)(c | 0x80u) : (unsigned char)'0';
        }
        before = c;
    }
}

/* A run of digits of a label in a paragraph's text: which they are (litryn_text_digits, `start` the
 * text's), and what of them the text holds itself. */
typedef struct litryn_label_run
{
    litryn_text_digits at;
    size_t label; /* Its label, of those of one realization. */
    litryn_label_digits own;
} litryn_label_run;

/* A paragraph, or a chunk of one, whose labels' digits are asked about, each run's `own` the
 * answer: its bytes, with the digits of the numbers it has now, whether text of the paragraph
 * stands before them and after them, its items, the first's text being `start`, and the composition
 * it takes its direction and its edges' amounts from (LANGUAGE §6), whose table `amounts` holds.
 * What it reads of the text beside a digit is what stands there, but for another label's digits. */
typedef struct litryn_label_question
{
    const litryn_typography_result *typography;
    const unsigned char *bytes;
    size_t start, length;
    bool before, after;
    /* It is a list's marker, all of it: one line, whose own width moves nothing else. A digit there
     * may have a place of its own where it is shown (litryn_typesetting_digit_glyphs). */
    bool marker;
    const litryn_text_item *items;
    size_t item_count;
    const litryn_composition_spec *composition; /* NULL: none is known. */
    const litryn_protrusion_tables *amounts;
    litryn_label_run *runs; /* In text order. */
    size_t run_count;
    /* litryn_u64, empty at first: what the one asked keeps to find again while the typography
     * stands. */
    litryn_vector *kept;
} litryn_label_question;

/* Answers a question: `own` of each of its runs. */
typedef litryn_result (*litryn_label_digits_fn)(void *user, const litryn_label_question *);
#endif
