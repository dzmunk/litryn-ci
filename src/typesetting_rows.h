#ifndef LITRYN_TYPESETTING_ROWS_H
#define LITRYN_TYPESETTING_ROWS_H
#include "litryn/vector.h"
#include "typesetting.h"

typedef struct litryn_shape_chunk litryn_shape_chunk;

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

/* One row of a shaping: a paragraph's records, or a part's of a long paragraph, cut before a
 * cluster that starts a grapheme. It says nothing of its place, so results share it wherever the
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
    /* Of plain text (litryn_shape_plain) at level zero, the script it stands in. */
    litryn_typesetting_script script;
    bool plain;
    unsigned char flags; /* LITRYN_SHAPE_ROW_ */
    unsigned char policy, base_level;
} litryn_shape_row;

enum
{
    LITRYN_SHAPE_ROW_BEGINS = 1,    /* A paragraph's first. */
    LITRYN_SHAPE_ROW_CAP = 2,       /* Its paragraph has a drop cap: in the first. */
    LITRYN_SHAPE_ROW_LINED = 4,     /* And a styled first line, */
    LITRYN_SHAPE_ROW_PROBE = 8,     /* shaped as a probe, */
    LITRYN_SHAPE_ROW_KEPT = 16,     /* whose letters keep their plain text's faces. */
    LITRYN_SHAPE_ROW_REGIONAL = 32, /* A run here has a region-default face. */
    LITRYN_SHAPE_ROW_OPENS = 64 /* A run starting here opens a context (litryn_typesetting_run). */
};

/* What a row's measure sums, after the records of each kind; its displacement sums `step`. */
enum
{
    LITRYN_SHAPE_RUNS = LITRYN_TYPESETTING_KINDS,
    LITRYN_SHAPE_BYTES,
    LITRYN_SHAPE_PARAGRAPHS,
    LITRYN_SHAPE_ITEMS
};

/* Flags of a row's measure: its own, and from this bit on its faces', a face's its place in the
 * result's list modulo LITRYN_SHAPE_FACES. */
#define LITRYN_SHAPE_FACE_SHIFT 8u
#define LITRYN_SHAPE_FACES 56u

litryn_result litryn_shape_rows_init(litryn_blocks *rows, litryn_allocator);

/* Where records are cut: before a cluster and the scalar and grapheme it starts with. `run` is the
 * first run that starts there or later, `item` that scalar's. */
typedef struct litryn_shape_cut
{
    size_t byte, item, run, record[LITRYN_TYPESETTING_KINDS];
} litryn_shape_cut;

/* Whether paragraph i's text is plain (litryn_shape_plain), and the script it stands in. */
bool litryn_shape_rows_plain(const litryn_blocks *rows, size_t i, litryn_typesetting_script *out);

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
} litryn_shape_part;

/* The rows of `old` that a part keeps, their items as `old` numbers them: those before the row a
 * cut of paragraph `first` is in, and those after the row a cut of paragraph `last` is in, NULL for
 * an end that keeps none. The records from copied[0] to the first cut and from the second one to
 * copied[1] are to be made again with those between the cuts, and a neighbouring row's where they
 * are few, so that rows made at each edit do not grow ever smaller. */
void litryn_shape_rows_around(const litryn_blocks *old, const litryn_shape_cut *head, size_t first,
                              const litryn_shape_cut *tail, size_t last, litryn_shape_part *part,
                              litryn_shape_cut copied[2]);
/* The rows of a paragraph, appended: it starts where the last one ends. `old` has those it keeps.
 * `records` holds the new shaping from its first record, borrowed for this call.
 * `faces` lists the result's faces (litryn_u64), which takes those of its runs that are new. */
litryn_result litryn_shape_rows_add(litryn_blocks *rows, const litryn_blocks *old,
                                    const litryn_typesetting_piece *records,
                                    litryn_shape_run_block *runs, const litryn_shape_part *part,
                                    litryn_vector *faces);

/* Rows [from, to) of a finished shaping `old`, the first of whose items is now `item`: shared, but
 * for the first when the row before it ends with other items. With `keys`, the block holding every
 * one of their runs from its record `at` on, each row reads its runs there instead. */
litryn_result litryn_shape_rows_share(litryn_blocks *rows, const litryn_blocks *old, size_t from,
                                      size_t to, size_t item, litryn_shape_run_block *keys,
                                      size_t at);
/* The first paragraph with a drop cap, a styled first line or a region-default face in a row from
 * `from` on; SIZE_MAX for none. */
size_t litryn_shape_rows_styled(const litryn_blocks *rows, size_t from);
/* The row paragraph i begins with, or the count of the rows for the count of paragraphs. */
size_t litryn_shape_rows_paragraph(const litryn_blocks *rows, size_t i);
#endif
