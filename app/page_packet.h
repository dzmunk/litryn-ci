#ifndef LITRYN_PAGE_PACKET_H
#define LITRYN_PAGE_PACKET_H
#include "native_inspection_packet.h"
#include "native_pages.h"

/* A publication's packet as its sections refer to it (PUBLISHING "Update transport"): the packet's
 * first two units, then page by page each page's, an entry of the page's segment for each. A page
 * whose name one of the last packet's pages has is that one, wherever it stood. Any other is made,
 * as every page of the first packet is: its runs of a word and its lines of a name that a page
 * before had are that one's units, and the rest are its own. Immutable once made and reference
 * counted.
 *
 * The units have no bytes but under verify: the packet's writer makes those a reader asks for from
 * the publication's records (litryn_packet_writer_unit), unit k of a page for entry k of its
 * segment. */
typedef struct litryn_page_packet
{
    litryn_allocator allocator;
    size_t references;
    litryn_rows pages;
    litryn_section_segment *head; /* The first two units. */
    litryn_vector segments; /* litryn_section_segment *: the head's, then a page's each, held by
                             * the above. */
    size_t length;          /* The packet's. */
} litryn_page_packet;

typedef struct litryn_page_packet_request
{
    litryn_allocator scratch, store; /* The store outlives every holder of the packet. */
    litryn_packet_writer *writer;
    /* The last packet, and an earlier one that may still have what the last has not; NULL for
     * none. */
    const litryn_page_packet *last, *earlier;
    /* Every page is made, each unit from the records, and what is taken must be the same. */
    bool verify;
    /* Optional: it gains the work (stage_work.h), a line read past and a unit encoded. */
    litryn_stage_count *counted;
} litryn_page_packet_request;

/* What a packet took of those before it: the pages all of whose units it did, and its units in
 * all. */
typedef struct litryn_page_packet_work
{
    size_t pages, units;
} litryn_page_packet_work;

litryn_result litryn_page_packet_make(const litryn_page_packet_request *request,
                                      litryn_page_packet_work *taken, litryn_page_packet **out);
litryn_page_packet *litryn_page_packet_hold(litryn_page_packet *);
/* NULL is ignored. */
void litryn_page_packet_drop(litryn_page_packet *);

/* The page whose units a segment stands for, looked for from page `from` on; SIZE_MAX for a
 * segment that is none's. */
size_t litryn_page_packet_page(const litryn_page_packet *, const litryn_section_segment *,
                               size_t from);
#endif
