#ifndef LITRYN_PARAGRAPH_KEY_H
#define LITRYN_PARAGRAPH_KEY_H
#include "litryn/vector.h"
#include "typesetting.h"

/* A generated number that composition reads only through its shaped glyphs and the hang of its edge
 * clusters (TEXT_COMPOSITION "Generated numbers"): its bytes from its row's first, and its run from
 * the first that starts there. It is a generated mapping of ASCII digits that is one whole shaping
 * run, no object, tab, drop cap or maths and joined to no neighbour. Every digit has the same
 * break, grapheme, bidirectional, script and joining classes, and a run's text is only context to
 * the shaping of its neighbours. */
typedef struct litryn_paragraph_number
{
    litryn_u32 start, length, run;
} litryn_paragraph_number;

/* What a line search reads of a row's text, as the row's result holds it (LITRYN_PARAGRAPH_TEXT):
 * this record, its numbers in order, `length` bytes and `digits` more, those of its numbers. The
 * bytes are exact normalized values, each place relative to the row and a repeated value named: no
 * source handle, padding, owner or place. A number is written as its run's shaped glyphs without
 * their identities, its digits as zeros: who compares keys adds what its edges hang by. The fonts
 * and what a request says to every paragraph are not in it.
 *
 * The bytes are its text, its pieces, their values, its numbers' runs, its breaks and its hyphens.
 * A piece is the text of one item in one run, or a hard break, which is in none. Those from `first`
 * on have its length and, by its offset among those from `dictionary` to `end`, its value: the
 * item's kind and object, how its run was shaped and what is drawn with it. */
typedef struct litryn_key_text
{
    litryn_u64 hash; /* Of its numbers and its bytes. */
    litryn_u32 text; /* The length of its text, */
    litryn_u32 runs; /* and how many runs start there. */
    litryn_u32 first, dictionary, end;
    litryn_u32 length, digits, number_count;
} litryn_key_text;

/* What a line search reads of a paragraph, as the paragraph's result holds it
 * (LITRYN_PARAGRAPH_KEY): this record and `length` bytes, how it is set, those from `own` on what
 * only its first lines read (its drop cap's, its styled first line's); and it holds its rows' texts
 * (litryn_paragraph_held). An edit makes those of the rows it changes. */
typedef struct litryn_paragraph_key
{
    litryn_u64 hash; /* Of its bytes and its texts'. */
    litryn_u32 own, length;
    litryn_u32 number_count, digits; /* Of all its texts. */
} litryn_paragraph_key;

static inline const litryn_paragraph_key *litryn_paragraph_key_in(const litryn_paragraph_result *r)
{
    return litryn_paragraph_records(r);
}

static inline const litryn_paragraph_key *
litryn_paragraph_key_of(const litryn_typesetting_paragraph *p)
{
    return litryn_paragraph_key_in(p->results[LITRYN_PARAGRAPH_KEY]);
}

static inline const unsigned char *litryn_paragraph_key_bytes(const litryn_paragraph_key *k)
{
    return (const unsigned char *)(k + 1);
}

/* The text of the paragraph's row i. */
static inline const litryn_key_text *litryn_paragraph_key_text(const litryn_paragraph_result *key,
                                                               size_t i)
{
    return litryn_paragraph_records(litryn_paragraph_held(key)[i]);
}

static inline const litryn_paragraph_number *litryn_key_text_numbers(const litryn_key_text *t)
{
    return (const litryn_paragraph_number *)(const void *)(t + 1);
}

static inline const unsigned char *litryn_key_text_bytes(const litryn_key_text *t)
{
    return (const unsigned char *)(litryn_key_text_numbers(t) + t->number_count);
}

static inline const unsigned char *litryn_key_text_digits(const litryn_key_text *t)
{
    return litryn_key_text_bytes(t) + t->length;
}

/* Whether two paragraphs' keys are the same but for their numbers' digits, and whether those are,
 * where they are. */
bool litryn_paragraph_key_equal(const litryn_paragraph_result *, const litryn_paragraph_result *);
bool litryn_paragraph_key_same_digits(const litryn_paragraph_result *,
                                      const litryn_paragraph_result *);

/* Bytes folded into a hash, the first into LITRYN_PARAGRAPH_KEY_HASH. */
#define LITRYN_PARAGRAPH_KEY_HASH UINT64_C(14695981039346656037)
litryn_u64 litryn_paragraph_key_hash(litryn_u64 hash, const void *bytes, size_t length);

/* The bytes of text that two paragraphs, the rows of each, have in pieces of the same values from
 * the start or to the end, up to `limit`: those of the first or the last `shared` rows, which they
 * are known to have in common, and those found past them, for which it adds the bytes of the values
 * it reads to `compared`. */
size_t litryn_paragraph_key_common(const litryn_blocks *was, const litryn_blocks *now,
                                   size_t shared, bool tail, size_t limit, size_t *compared);

/* Fills the slots of every row of the shaping `shaped` reports that has no text and of every
 * paragraph that has no key (litryn_paragraphs_fill), and makes again the key of each its `changes`
 * has, which are to have those whose breaks or hyphens are others: neither holds anything else the
 * shaping does not sign. Without such a report (NULL) every paragraph's is. Adds the bytes of those
 * made to `bytes`. `verified`, where given, is whether every row and every paragraph has the very
 * one made of it now. */
litryn_result litryn_paragraph_keys_fill(litryn_typesetting_result *,
                                         const litryn_typesetting_report *shaped, size_t *bytes,
                                         bool *verified);

/* Appends one exact key field as a self-delimiting unsigned LEB128 value; every key
 * field uses this encoding, so equal field sequences are equal byte strings. */
litryn_result litryn_paragraph_key_number(litryn_vector *, litryn_u64);
#endif
