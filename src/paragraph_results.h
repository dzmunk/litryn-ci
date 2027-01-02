#ifndef LITRYN_PARAGRAPH_RESULTS_H
#define LITRYN_PARAGRAPH_RESULTS_H

#include "blocks.h"
#include "litryn/types.h"
#include "litryn/vector.h"
#include "stage_work.h"

/* What the stages after shaping make of the text, each in a slot of the shaping's rows
 * (litryn_shape_row): of a paragraph, in its first row, or of each row's own text, which reads no
 * more of the text beside it than the first character of the paragraph's next row. A shaping that
 * keeps a row keeps what was made of it. It keeps what was made of a paragraph with all of its rows
 * alone. So a stage has no list of its own and need not know what an edit changed: it fills what is
 * empty (litryn_paragraphs_fill). */
typedef enum litryn_paragraph_slot
{
    LITRYN_PARAGRAPH_SETUP, /* text_paragraph_setup.c */
    LITRYN_PARAGRAPH_KEY,   /* paragraph_key.h */
    LITRYN_PARAGRAPH_OWN,   /* So many slots are a paragraph's, and those from here on a row's. */
    LITRYN_PARAGRAPH_BREAKS = LITRYN_PARAGRAPH_OWN, /* linebreak.h */
    LITRYN_PARAGRAPH_HYPHENS,                       /* hyphenation.h */
    /* Those from here on read its glyphs, those before it where a cluster can be parted alone. */
    LITRYN_PARAGRAPH_SET,
    LITRYN_PARAGRAPH_TEXT = LITRYN_PARAGRAPH_SET, /* paragraph_key.h */
    LITRYN_PARAGRAPH_SLOTS
} litryn_paragraph_slot;

/* A stretch of the paragraph's or the row's text, from its start. */
typedef struct litryn_paragraph_stretch
{
    litryn_u32 start, length;
} litryn_paragraph_stretch;

/* A stage's records of one paragraph or one row, `count` of them, then the `held` results of its
 * rows it stands on, and the `lacked` stretches of its text whose table (a language's patterns, a
 * script's word list) was not to be had. They are flat and say nothing of where the text stands.
 * Immutable once made, and freed with its last holder. */
typedef struct litryn_paragraph_result
{
    litryn_allocator allocator;
    size_t references, size; /* The size is the allocation's. */
    litryn_u64 key;          /* What the stage's settings said when it was made. */
    litryn_u32 count, lacked;
    litryn_u32 record_size;
    litryn_u32 flags; /* What the stage marks it with, LITRYN_PARAGRAPH_MARKS bits of its own. */
    litryn_u32 held;
} litryn_paragraph_result;

/* The stages share the marks: the breaks' is the last one (litryn_linebreak_mark). */
#define LITRYN_PARAGRAPH_MARKS 16u

static inline const void *litryn_paragraph_records(const litryn_paragraph_result *r)
{
    return r + 1;
}

static inline const litryn_paragraph_stretch *
litryn_paragraph_lacked(const litryn_paragraph_result *r)
{
    return (const litryn_paragraph_stretch *)(const void *)((const unsigned char *)r + r->size) -
           r->lacked;
}

/* The results it holds. */
static inline const litryn_paragraph_result *const *
litryn_paragraph_held(const litryn_paragraph_result *r)
{
    return (const litryn_paragraph_result *const *)(const void *)litryn_paragraph_lacked(r) -
           r->held;
}

/* A result of the vectors' elements, whose alignment is at most its own, with the caller's one
 * reference. */
litryn_result litryn_paragraph_result_make(litryn_allocator, const litryn_vector *records,
                                           const litryn_vector *lacked,
                                           litryn_paragraph_result **out);
/* The same of records and the results (const litryn_paragraph_result *) it holds. */
litryn_result litryn_paragraph_result_make_on(litryn_allocator, const litryn_vector *records,
                                              const litryn_vector *held,
                                              litryn_paragraph_result **out);
/* Another holder (NULL: none), and one gone. */
void litryn_paragraph_result_hold(const litryn_paragraph_result *);
void litryn_paragraph_result_drop(const litryn_paragraph_result *);

/* What a slot of a shaping was last filled under. */
typedef struct litryn_paragraph_filled
{
    litryn_u64 generation, tables;         /* The first the shaping's. */
    const litryn_paragraph_result *shared; /* The shared settings, its records; NULL for none. */
    bool settings;
} litryn_paragraph_filled;

/* A stage whose result for a paragraph, or for a row where the slot is a row's, is made of the
 * text's records in the shaping, of what the stages before this one made of it, and what else it
 * says it reads. */
typedef struct litryn_paragraph_result_stage
{
    litryn_paragraph_slot slot;
    /* Whether it reads settings, the paragraph's own (its layout inputs among them) or `shared`
     * ones, shared_count words. While those are the last fill's, only the paragraphs whose own may
     * be other are asked (litryn_typesetting_report.told). */
    bool settings;
    const litryn_u64 *shared;
    size_t shared_count;
    /* Optional: what the settings of paragraph i say, exactly. One asked is made again only where
     * its result was made under others; without a key it is, and compared. */
    litryn_u64 (*key)(void *user, size_t i);
    void *user;
    litryn_u64
        tables; /* Another where a table lacked may be had: those that lacked one ask again. */
    /* Optional, without a key, in a slot of the paragraph's: it reads its result for the paragraph
     * before, which is put here for each it makes (NULL for the first). One that follows another
     * paragraph, or one whose records are others now, is asked too. */
    const litryn_paragraph_result **before;
    /* The result of paragraph i, or of row i of the shaping (litryn_shape_row_text_at). */
    litryn_result (*make)(void *maker, size_t i, litryn_allocator, litryn_paragraph_result **out);
    void *maker;
    /* Whether the records of two results, as many in each, are the same; NULL: their bytes are. */
    bool (*same)(const litryn_paragraph_result *, const litryn_paragraph_result *);
} litryn_paragraph_result_stage;

struct litryn_typesetting_result;
struct litryn_typesetting_report;
struct litryn_typesetting_view;

/* Fills the stage's slot in every paragraph or row of `text`, which `shaped` reports: those without
 * a result, those that lacked a table once the tables are others, and those asked whose result is
 * another now. `changes`, where given, tells what changed in the text since some earlier one, in
 * its numbering (litryn_edit_range); each paragraph that had other records is made one change with
 * it (litryn_edit_ranges_follow). Counts the results made, and the paragraphs that had some it
 * looks at again; the rows a cut of the list joins (LITRYN_BLOCK_JOINED) are the list's. A failure
 * leaves both as they were. */
litryn_result litryn_paragraphs_fill(struct litryn_typesetting_result *text,
                                     const struct litryn_typesetting_report *shaped,
                                     const litryn_paragraph_result_stage *stage,
                                     litryn_vector *changes, litryn_stage_count *work);

/* A stage that makes its result of a row when it first reads that, and not with the text's: of the
 * row's own records and the stage's settings alone. It is held with the row's glyphs, in whichever
 * shaping has them, and stands as long as the settings are those it was made under. Made under
 * others it takes the place of the one before. */
typedef struct litryn_row_reads
{
    unsigned stage;                /* litryn_row_read_stage. */
    const unsigned char *settings; /* What they say, exactly. */
    size_t settings_size;
    /* The same as the results hold it, one record for all: found in the first of them that stands
     * or made with the first made. NULL at first, and then the reader's to drop. */
    const litryn_paragraph_result *said;
    /* The result of row `row` of the text, which holds the results `held` (`said` alone). */
    litryn_result (*make)(void *maker, size_t row, litryn_allocator, const litryn_vector *held,
                          litryn_paragraph_result **out);
    void *maker;
    bool verify; /* A result that stands is made again and has to be the same. */
} litryn_row_reads;

struct litryn_shape_row;
/* The stage's result of `r`, row `row` of the text, held as long as the text is or until another
 * takes its place. */
litryn_result litryn_row_read(const struct litryn_shape_row *r, size_t row, litryn_row_reads *,
                              const litryn_paragraph_result **out);
/* The first row from `row` on whose result in the slot lacked a table, SIZE_MAX for none; and
 * whether one of paragraph i's did. */
size_t litryn_paragraph_row_lacking(const struct litryn_typesetting_view *, litryn_paragraph_slot,
                                    size_t row);
bool litryn_paragraph_lacks(const struct litryn_typesetting_view *, litryn_paragraph_slot,
                            size_t i);
/* The marks of all the slots' results, folded, and the first paragraph from i on with a result that
 * has one of `marks`; SIZE_MAX for none. */
litryn_u32 litryn_paragraph_marks(const struct litryn_typesetting_view *);
size_t litryn_paragraph_marked(const struct litryn_typesetting_view *, size_t i, litryn_u32 marks);
/* The check of a fill: whether every paragraph or row has the very result the stage makes of it
 * now. */
litryn_result litryn_paragraphs_filled(const struct litryn_typesetting_result *text,
                                       const litryn_paragraph_result_stage *stage, bool *filled);

/* Reads, in order, the records a stage made of a paragraph's rows, each of which starts with a byte
 * counted from its row's first (litryn_u32), none before the last one's. A place where two rows
 * meet is the first one's. */
typedef struct litryn_row_records
{
    const litryn_blocks *rows;
    litryn_paragraph_slot slot;
    const struct litryn_shape_row *row;    /* The one it stands in, */
    size_t index, first, end;              /* its number, those lying together with it, */
    size_t start;                          /* and its first byte in the text. */
    const litryn_paragraph_result *result; /* What the slot holds there; NULL for not yet. */
    size_t at;                             /* The record it stands before. */
} litryn_row_records;

/* Stands before the first record of paragraph i at `byte`, at most its end, or after it. */
litryn_row_records litryn_row_records_from(const struct litryn_typesetting_view *,
                                           litryn_paragraph_slot, size_t i, size_t byte);
/* Stands before the first record of a row, or behind its last one. */
litryn_row_records litryn_row_records_in(const litryn_blocks *rows, litryn_paragraph_slot,
                                         size_t row, bool end);
/* The record after it, or the one before, which it then stands behind or before, and in *start its
 * row's first byte; NULL where the paragraph has no more. */
const void *litryn_row_records_next(litryn_row_records *, size_t *start);
const void *litryn_row_records_previous(litryn_row_records *, size_t *start);
#endif
