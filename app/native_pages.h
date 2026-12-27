#ifndef LITRYN_NATIVE_PAGES_H
#define LITRYN_NATIVE_PAGES_H
#include "driver_rows.h"
#include "section_units.h"

/* A publication's pages as one part of its output shows them: a driver sequence of one row a page,
 * each holding the page's part, with nothing in it that changes with the page's place. A part is
 * known by its name, all that it is made from: a page whose name a page of the last sequence has
 * takes that one's part, wherever it stood, and the others are made, in one call. The same is done
 * for the first sequence, where every page is made. */

/* The part of a page. Immutable once made and reference counted. */
typedef struct litryn_page_part litryn_page_part;

struct litryn_page_part
{
    litryn_allocator allocator; /* Outlives every holder. */
    size_t references;
    /* Frees what else it holds, and itself (its kind's; the last holder's drop calls it). */
    void (*release)(litryn_page_part *);
    /* What it was made from, which litryn_pages_build says of it. Without a name it is like no
     * other. */
    unsigned char *name;
    size_t name_length;
    litryn_u64 hash;
    /* What else it is found by in a sequence (litryn_driver_sequence_lookup). */
    const litryn_u64 *keys;
    size_t key_count;
    litryn_u64 flags;                /* LITRYN_PAGE_ and its kind's. */
    litryn_section_segment *segment; /* What the output says of the page. */
};

/* The page is pending and has never been made: its part shows an empty one. */
#define LITRYN_PAGE_BLANK 1u

/* Gives back one reference; NULL is ignored. */
void litryn_page_part_drop(litryn_page_part *);

typedef struct litryn_pages_request
{
    litryn_allocator scratch, store; /* The store outlives every holder of the sequence. */
    size_t count;
    /* Per page, up to ends[page]: its name. Pages of the same name have the same part. */
    const unsigned char *names;
    const size_t *ends;
    /* Per page: it is pending, and shows what the page of its number showed last, if anything.
     * NULL: none is. */
    const bool *pending;
    /* The last sequence, whose pages mostly stand, and an earlier one that may still have a page
     * the last has not. NULL for none. */
    const litryn_rows *last, *earlier;
    /* The parts of the pages listed, ascending, each with one reference: near[k] is the part that
     * stood in page k's place, or NULL. On a failure those made are the caller's to drop. */
    litryn_result (*make)(void *user, const size_t *pages, litryn_page_part *const *near,
                          size_t count, litryn_page_part **out);
    /* Whether two parts of one name are the same. */
    bool (*same)(const litryn_page_part *, const litryn_page_part *);
    void *user;
    /* Every page is made, and one taken must be the same. */
    bool verify;
} litryn_pages_request;

/* The sequence, in *out, and in `changes` (of litryn_edit_range, empty) the pages of the last
 * sequence that others stand for now; without one, all pages as put in at its start. *made is how
 * many parts were made. */
litryn_result litryn_pages_build(const litryn_pages_request *request, litryn_vector *changes,
                                 size_t *made, litryn_rows *out);

/* A page's part in a sequence, borrowed; NULL past the last. */
static inline litryn_page_part *litryn_pages_part(const litryn_rows *rows,
                                                  litryn_driver_reader *reader, size_t page)
{
    return (litryn_page_part *)(uintptr_t)litryn_driver_record_at(rows->sequence, reader, page);
}
#endif
