#ifndef LITRYN_PAGE_SEMANTIC_STORAGE_H
#define LITRYN_PAGE_SEMANTIC_STORAGE_H
#include "native_edit_capture.h"

enum
{
    SET_COMPONENT = 1,
    SET_TARGET = 2,
    SET_AUTHORITY = 4,
    SET_SOURCE = 8
};

/* A run of a page's items, [lo, hi), and the flow of the lines reading them. */
typedef struct page_run
{
    size_t lo, hi;
    unsigned flow;
} page_run;

/* Only newly signed bytes live in this block. A later page takes a slice
 * of the original block, never a link to a previous page or capture. */
typedef struct item_block
{
    litryn_allocator allocator;
    size_t references, size;
    unsigned char data[];
} item_block;

/* One line's piece of a page's items part: items [lo, hi) of its run `run`, signed with numbers
 * relative to the piece (its logical start `origin`, and the first of each kind it reads:
 * `base`, those `set` holds), at bytes [offset, offset + length) of its item block. The
 * page's bytes give after it the piece's origin and bases relative to the page's. `line`: its
 * line on its page. While a page is signed its numbers are the capture's; in a page chunk the
 * items are relative to their run's first, the origin to its flow's logical base on the page and
 * the bases it sets to that flow's. */
typedef struct page_piece
{
    item_block *block; /* NULL while the new bytes are in the signer. */
    size_t offset, length, lo, hi, run, line, origin;
    size_t line_lo, line_hi; /* The items its line's own extent reads, as its move proves them. */
    litryn_page_semantic_base base;
    unsigned set;
} page_piece;

/* A page's semantic signature as a chunk: immutable once built, freed with its last reference,
 * so a later capture of the story whose page reads the same items moved and signs the same rest
 * takes it by reference. Followed by its pieces, one per line in line order, then its `length`
 * bytes: the items part, [0, items_end), then its paragraphs' kinds and gaps. `set`: of each flow
 * the kinds whose bases the items part set; `runs`: how many item ranges the page reads. */
typedef struct page_chunk
{
    litryn_allocator allocator;
    size_t references, size;
    size_t length, items_end, lines, runs;
    unsigned set[LITRYN_PAGE_FLOWS];
} page_chunk;

#define PAGE_HEAD \
    ((sizeof(page_chunk) + _Alignof(page_piece) - 1) / _Alignof(page_piece) * _Alignof(page_piece))

static inline page_piece *chunk_pieces(const page_chunk *c)
{
    return (page_piece *)(void *)((unsigned char *)(void *)(page_chunk *)c + PAGE_HEAD);
}

static inline const unsigned char *chunk_bytes(const page_chunk *c)
{
    return (const unsigned char *)(chunk_pieces(c) + c->lines);
}

/* Page-local scratch and destination. Blocks never hold the scratch allocator. */
typedef struct page_storage
{
    litryn_allocator allocator;
    litryn_vector items;
    litryn_stage_count *work;
} page_storage;

bool litryn_page_pieces_equal(const page_piece *p, const unsigned char *scratch,
                              const page_chunk *other);
bool litryn_page_signatures_equal(const page_chunk *x, const page_chunk *y);
void litryn_page_chunk_release(const page_chunk *c);
litryn_result litryn_page_chunk_make(page_storage *storage, const unsigned char *head,
                                     size_t head_length, const unsigned char *tail,
                                     size_t tail_length, size_t items_end, const page_piece *pieces,
                                     size_t lines, size_t runs,
                                     const unsigned set[LITRYN_PAGE_FLOWS], const page_run *made,
                                     const litryn_page_semantic_bases *bases,
                                     const page_chunk **out);
#endif
