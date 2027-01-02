#ifndef LITRYN_TYPESETTING_ROWS_H
#define LITRYN_TYPESETTING_ROWS_H
#include "litryn/vector.h"
#include "typesetting.h"

struct litryn_shape_loose; /* typesetting_analysis.h */

typedef struct litryn_shape_chunk litryn_shape_chunk;

/* The records of text just shaped, as shaping made them. */
typedef struct litryn_shape_records
{
    const litryn_typesetting_scalar *scalars;
    const litryn_typesetting_grapheme *graphemes;
    const litryn_typesetting_glyph *glyphs;
    const litryn_typesetting_cluster *clusters;
} litryn_shape_records;

/* Run records that rows hold together. A changed string pool needs a block with fresh keys,
 * independent of the held glyph records. */
typedef struct litryn_shape_run_block
{
    litryn_vector records; /* litryn_typesetting_run */
    size_t references;
} litryn_shape_run_block;

/* The vector's runs as a block, the caller's one reference; NULL for none. */
litryn_result litryn_shape_take_runs(litryn_vector *, litryn_shape_run_block **);
void litryn_shape_drop_runs(litryn_shape_run_block *);

/* Whether text can be read from character `c` on without what `before` ends, and what `before`
 * ends knowing only `c`: a letter or an ideograph after a space or a tab, or one ideograph after
 * another. No line break rule and no word reaches further over such a place. A digit does not
 * stand apart (a number is read from its prefix), nor a letter that can be read with the next. */
bool litryn_shape_apart(litryn_u32 before, litryn_u32 c);

/* One row of a shaping: a paragraph's records, or a part's of a long paragraph, cut before a
 * cluster that starts a grapheme and stands apart (litryn_shape_apart). It stands between the same
 * two clusters of its paragraph in every result holding it, so what an analysis of the text finds
 * in it alone is found there too. It says nothing of its place, so results share it wherever the
 * paragraph stands: its numbers are its shaping's, and its place's are sums of the rows before it.
 * A row owns one chunk and holds the runs starting in it; a run may go on into the rows after it,
 * so where a run ends is where the next one starts. */
typedef struct litryn_shape_row
{
    litryn_shape_chunk *chunk;    /* Held. */
    litryn_shape_run_block *runs; /* Held; NULL when no run starts here. */
    litryn_u64 faces;             /* A bit for each face of its runs (LITRYN_SHAPE_FACES). */
    litryn_u32 first[LITRYN_TYPESETTING_KINDS], count[LITRYN_TYPESETTING_KINDS];
    litryn_u32 run, run_count; /* The first run starting here, as its clusters number it. */
    litryn_u32 run_at;         /* And in the block. */
    litryn_u32 logical, bytes; /* Its text: the shaping's number of its first byte. */
    litryn_u32 item;           /* The shaping's number of its first item. */
    litryn_u32 step;           /* From the first item of the row before it. */
    litryn_u32 first_line;     /* In a paragraph's first row; UINT32_MAX for none. */
    litryn_u16 flags;          /* LITRYN_SHAPE_ROW_ */
    litryn_u16 open;           /* The bracket pairs open where it starts, */
    litryn_u16 openers;        /* and its brackets that no other closes. */
    unsigned char policy, base_level;
    /* What later stages made of its text and, in a paragraph's first row, of the paragraph
     * (paragraph_results.h), held; NULL for what is to be made. */
    const litryn_paragraph_result *results[LITRYN_PARAGRAPH_SLOTS];
} litryn_shape_row;

enum
{
    LITRYN_SHAPE_ROW_BEGINS = 1, /* A paragraph's first. */
    LITRYN_SHAPE_ROW_CAP = 2,    /* Its paragraph has a drop cap: in the first. */
    LITRYN_SHAPE_ROW_LINED = 4,  /* And a styled first line, */
    LITRYN_SHAPE_ROW_PROBE = 8,  /* shaped as a probe, */
    LITRYN_SHAPE_ROW_KEPT = 16,  /* whose letters keep their plain text's faces. */
    LITRYN_SHAPE_ROW_TOLD = 32,  /* A run starting here has a face layout tells of. */
    LITRYN_SHAPE_ROW_OPENS = 64, /* A run starting here opens a context (litryn_typesetting_run). */
    LITRYN_SHAPE_ROW_UNCLOSED = 128, /* A bracket here has no partner that closes it, */
    LITRYN_SHAPE_ROW_UNOPENED = 256, /* or that opens it. */
    LITRYN_SHAPE_ROW_FAR = 512 /* A character here reaches far (litryn_shape_reach), or one stands
                                * in LITRYN_SHAPE_NESTED pairs. */
};

/* What the clusters of one run in a row advance: all of them together, in design units, and whether
 * one of them goes back. */
typedef struct litryn_shape_advance
{
    int64_t sum;
    bool backward;
} litryn_shape_advance;

/* Those of the runs in a row, of each one its clusters there: first, where *on, the run that goes
 * on into it, then those that start in it. */
const litryn_shape_advance *litryn_shape_row_advances(const litryn_shape_row *, bool *on);

/* The stages that make a result of a row when they first read it (litryn_row_read): what its runs
 * measure together (lineflow.h), and the certificates of its spaces (paragraph_fast.h). */
typedef enum litryn_row_read_stage
{
    LITRYN_ROW_READ_RUNS,
    LITRYN_ROW_READ_SPACES,
    LITRYN_ROW_READ_STAGES
} litryn_row_read_stage;

/* Where that result is held, NULL for none, and the allocator of what is held there. */
const litryn_paragraph_result **litryn_shape_row_read(const litryn_shape_row *,
                                                      litryn_row_read_stage, litryn_allocator *);

/* What a row's measure sums, after the records of each kind; its displacement sums `step`. */
enum
{
    LITRYN_SHAPE_RUNS = LITRYN_TYPESETTING_KINDS,
    LITRYN_SHAPE_BYTES,
    LITRYN_SHAPE_PARAGRAPHS,
    LITRYN_SHAPE_ITEMS
};

/* Flags of a row's measure: its own; the slots without a result, those whose result lacked a table,
 * and the results' marks, of a paragraph's slots in its first row alone; and in the last ones its
 * faces', a face's its place in the result's list modulo LITRYN_SHAPE_FACES. */
#define LITRYN_SHAPE_EMPTY(slot) (UINT64_C(1) << (10u + (slot)))
#define LITRYN_SHAPE_LACKING(slot) (UINT64_C(1) << (15u + (slot)))
#define LITRYN_SHAPE_MARK_SHIFT 20u
#define LITRYN_SHAPE_FACE_SHIFT 36u
#define LITRYN_SHAPE_FACES 28u
_Static_assert(LITRYN_PARAGRAPH_SLOTS <= 5, "a row's flags have room for five slots");

litryn_result litryn_shape_rows_init(litryn_blocks *rows, litryn_allocator);

/* Where records are cut: before a cluster and the scalar and grapheme it starts with. `run` is the
 * first run that starts there or later, `item` that scalar's. */
typedef struct litryn_shape_cut
{
    size_t byte, item, run, record[LITRYN_TYPESETTING_KINDS];
} litryn_shape_cut;

/* So many pairs within one another are read with their whole paragraph: a text then has room in the
 * bidirectional algorithm's stack for all but as many brackets that no other closes. */
#define LITRYN_SHAPE_NESTED 16u
/* The nearest letter to bytes [from, to) of a paragraph at level `base` that settles what is read
 * on each side of it (litryn_shape_settles): the last before them with `back`, else the first after
 * them. No place between stands in fewer bracket pairs than the letter does, whose number *open is
 * then, no more than it was; one that stands in some is at the paragraph's own level. Its scalar;
 * SIZE_MAX, with none open, where the paragraph has no such letter there. */
size_t litryn_shape_rows_settled(const litryn_blocks *rows, unsigned char base, size_t from,
                                 size_t to, bool back, size_t *open);
/* What is loose in paragraph i's text; `open` need not go past LITRYN_SHAPE_OPEN_MOST. */
struct litryn_shape_loose litryn_shape_rows_loose(const litryn_blocks *rows, size_t i);

/* Rows [from, to) of an earlier shaping, none where the two are one, and the item the first of
 * them starts with now. */
typedef struct litryn_shape_kept
{
    size_t from, to, item;
} litryn_shape_kept;

/* A paragraph shaped: the records made, `made` telling their text (all of the paragraph's where
 * none is kept) and their numbers in the shaping and the block, between rows an earlier shaping
 * has. The records made go on with run `on` of that shaping, NULL where they start with one of
 * their own; their clusters number the block's runs from one, the run going on as the one before.
 */
typedef struct litryn_shape_part
{
    litryn_typesetting_paragraph made;
    litryn_shape_kept before, after;
    const litryn_typesetting_run *on;
    /* Rows [said_from, said_to) of that shaping, none where the two are one: their text is the
     * records' made, in the same styles, but for which digits it has. */
    size_t said_from, said_to;
} litryn_shape_part;

/* The rows of `old` that a part keeps, their items as `old` numbers them: those before the row a
 * cut of paragraph `first` is in, and those after the row a cut of paragraph `last` is in, NULL for
 * an end that keeps none. The records from copied[0] to the first cut and from the second one to
 * copied[1] are to be made again with those between the cuts: next to a row kept one cluster at
 * least, and a neighbouring row's where they are few, so that rows made at each edit do not grow
 * ever smaller. */
void litryn_shape_rows_around(const litryn_blocks *old, const litryn_shape_cut *head, size_t first,
                              const litryn_shape_cut *tail, size_t last, litryn_shape_part *part,
                              litryn_shape_cut copied[2]);
/* The rows of a paragraph, appended: it starts where the last one ends. `old` has those it keeps.
 * `records` holds the new shaping from its first record, borrowed for this call.
 * `faces` lists the result's faces (litryn_u64), which takes those of its runs that are new. */
litryn_result litryn_shape_rows_add(litryn_blocks *rows, const litryn_blocks *old,
                                    const litryn_shape_records *records,
                                    litryn_shape_run_block *runs, const litryn_shape_part *part,
                                    litryn_vector *faces);

/* Rows [from, to) of a finished shaping `old`, the first of whose items is now `item`: shared, but
 * for the first when the row before it ends with other items. With `keys`, the block holding every
 * one of their runs from its record `at` on, each row reads its runs there instead. */
litryn_result litryn_shape_rows_share(litryn_blocks *rows, const litryn_blocks *old, size_t from,
                                      size_t to, size_t item, litryn_shape_run_block *keys,
                                      size_t at);

/* What `slot` of a shaping was last filled under, and a fill's end, which takes the reference to
 * its shared settings: `rows`, where some were made, take the place of the shaping's, from which
 * only their results differ. */
litryn_paragraph_filled litryn_typesetting_filled(const litryn_typesetting_result *,
                                                  litryn_paragraph_slot slot);
void litryn_typesetting_fill(litryn_typesetting_result *, litryn_blocks *rows,
                             litryn_paragraph_slot slot, const litryn_paragraph_filled *);
/* The paragraph of the first row from `from` on that has one of `flags`; SIZE_MAX for none. */
size_t litryn_shape_rows_flagged(const litryn_blocks *rows, size_t from, litryn_u64 flags);
/* The row paragraph i begins with, or the count of the rows for the count of paragraphs; and the
 * paragraph a row is of. */
size_t litryn_shape_rows_paragraph(const litryn_blocks *rows, size_t i);
size_t litryn_shape_row_paragraph(const litryn_blocks *rows, size_t row);

/* The row a place stands at. */
static inline const litryn_shape_row *litryn_shape_row_in(const litryn_blocks_place *p)
{
    return (const litryn_shape_row *)p->run + (p->index - p->first);
}

/* The row run `run` starts in, *at moved there from the one last asked for (all zero for none). */
static inline const litryn_shape_row *litryn_shape_row_of(const litryn_blocks *rows, size_t run,
                                                          litryn_blocks_place *at)
{
    if (!at->run || run - at->prefix[LITRYN_SHAPE_RUNS] >= litryn_shape_row_in(at)->run_count)
    {
        litryn_blocks_place_near(rows, LITRYN_SHAPE_RUNS, run, at);
    }
    return litryn_shape_row_in(at);
}

/* Where the text of a row is in its view, for a stage that reads it row by row. */
typedef struct litryn_shape_row_text
{
    size_t paragraph, logical_start, logical_length;
    size_t first_scalar, scalar_count, first_grapheme, grapheme_count, first_cluster;
    bool ends; /* It is the paragraph's last row. */
} litryn_shape_row_text;

litryn_shape_row_text litryn_shape_row_text_at(const litryn_typesetting_view *, size_t row);
#endif
