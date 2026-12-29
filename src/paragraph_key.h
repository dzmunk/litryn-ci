#ifndef LITRYN_PARAGRAPH_KEY_H
#define LITRYN_PARAGRAPH_KEY_H
#include "litryn/vector.h"
#include "typesetting.h"

#include <string.h>

/* A generated number that composition reads only through its shaped glyphs and the hang of its edge
 * clusters (TEXT_COMPOSITION "Generated numbers"): its bytes and its run, counted from its
 * paragraph's. It is a generated mapping of ASCII digits that is one whole shaping run, no object,
 * tab, drop cap or maths and joined to no neighbour, in a paragraph without a styled first line.
 * Every digit has the same break, grapheme, bidirectional, script and joining classes, and a run's
 * text is only context to the shaping of its neighbours. */
typedef struct litryn_paragraph_number
{
    litryn_u32 start, length, run;
} litryn_paragraph_number;

/* What a line search reads of a paragraph's text, as the paragraph's result holds it
 * (LITRYN_PARAGRAPH_KEY): this record, its numbers in order, `length` bytes and `digits` more,
 * those of its numbers. The bytes are exact normalized values, each item's places relative to it
 * and a repeated item named by its value: no source handle, padding, owner or place. A number is
 * written as its run's shaped glyphs without their identities, its digits as zeros: who compares
 * keys adds what its edges hang by. The fonts and what a request says to every paragraph are not in
 * it.
 *
 * The bytes are its policy, its text, its numbers' runs, its breaks and its hyphens: of the policy,
 * what only its first lines read (its drop cap's, its styled first line's) is from `own` to
 * `policy`. Each item from `first` on names a value in the dictionary at `dictionary` by its byte
 * offset, and [first, end), the names and the dictionary, are a search's position-independent proof
 * at either end of the text. */
typedef struct litryn_paragraph_key
{
    litryn_u64 hash; /* Of its numbers and its bytes. */
    litryn_u32 own, policy, first, dictionary, end;
    litryn_u32 length, digits, number_count;
} litryn_paragraph_key;

static inline const litryn_paragraph_key *
litryn_paragraph_key_of(const litryn_typesetting_paragraph *p)
{
    return litryn_paragraph_records(p->results[LITRYN_PARAGRAPH_KEY]);
}

static inline const litryn_paragraph_number *
litryn_paragraph_key_numbers(const litryn_paragraph_key *k)
{
    return (const litryn_paragraph_number *)(const void *)(k + 1);
}

static inline const unsigned char *litryn_paragraph_key_bytes(const litryn_paragraph_key *k)
{
    return (const unsigned char *)(litryn_paragraph_key_numbers(k) + k->number_count);
}

static inline const unsigned char *litryn_paragraph_key_digits(const litryn_paragraph_key *k)
{
    return litryn_paragraph_key_bytes(k) + k->length;
}

/* Whether two are the same but for their numbers' digits, and whether those are. */
static inline bool litryn_paragraph_key_equal(const litryn_paragraph_key *a,
                                              const litryn_paragraph_key *b)
{
    return a == b ||
           (a->length == b->length && a->number_count == b->number_count &&
            !memcmp(a, b, (size_t)(litryn_paragraph_key_digits(a) - (const unsigned char *)a)));
}

static inline bool litryn_paragraph_key_same_digits(const litryn_paragraph_key *a,
                                                    const litryn_paragraph_key *b)
{
    return a == b || (a->digits == b->digits && !memcmp(litryn_paragraph_key_digits(a),
                                                        litryn_paragraph_key_digits(b), a->digits));
}

/* Bytes folded into a hash, the first into LITRYN_PARAGRAPH_KEY_HASH. */
#define LITRYN_PARAGRAPH_KEY_HASH UINT64_C(14695981039346656037)
litryn_u64 litryn_paragraph_key_hash(litryn_u64 hash, const void *bytes, size_t length);

/* The bytes of text covered by equal items from the start or end, up to limit. */
size_t litryn_paragraph_key_common(const litryn_paragraph_key *, const litryn_paragraph_key *,
                                   bool tail, size_t limit);

/* Fills the slot of every paragraph of the shaping `shaped` reports that has no key
 * (litryn_paragraphs_fill), and makes again that of each its `changes` has, which are to have those
 * whose breaks or hyphens are others: a key holds nothing else the shaping does not sign. Without
 * such a report (NULL) every paragraph's is. Adds the bytes of those made to `bytes`. `verified`,
 * where given, is whether every paragraph has the very key made of it now. */
litryn_result litryn_paragraph_keys_fill(litryn_typesetting_result *,
                                         const litryn_typesetting_report *shaped, size_t *bytes,
                                         bool *verified);

/* Appends one exact key field as a self-delimiting unsigned LEB128 value; every key
 * field uses this encoding, so equal field sequences are equal byte strings. */
litryn_result litryn_paragraph_key_number(litryn_vector *, litryn_u64);
#endif
