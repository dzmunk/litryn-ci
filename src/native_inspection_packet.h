#ifndef LITRYN_NATIVE_INSPECTION_PACKET_H
#define LITRYN_NATIVE_INSPECTION_PACKET_H
#include "litryn/vector.h"
#include "native_edit.h"
#include "stage_work.h"

/* The two private little-endian forms an inspection and its editing index leave the program in
 * (OUTPUT): the publication packet, a unit for each page, run and line, which the editor's reader
 * takes runs from; and the flat packet, every record in one array of its kind with the
 * publication's own numbers, which stands for the same publication in one way only and so proves
 * two to be the same. No native structures or pointers cross this boundary. Every operation
 * preserves its outputs on failure. `cap` bounds the flat packet's length, of the publication
 * packet too, so that both admit the same publications; storage_bytes includes a decoder's staging
 * overlap. */

/* Visits the flat packet's very bytes in bounded temporary records. Callback bytes are borrowed
 * only during the call; callbacks must not mutate or destroy either input owner. No allocation or
 * query-index construction. Failure leaves length unchanged; callbacks may have observed a prefix
 * and must stage their own output. */
typedef litryn_result (*litryn_native_packet_visitor)(void *, const unsigned char *, size_t);
litryn_result litryn_native_inspection_encode(litryn_allocator, const litryn_native_inspection *,
                                              const litryn_native_edit *, size_t cap,
                                              litryn_vector *);
litryn_result litryn_native_inspection_decode(litryn_allocator, const void *, size_t, size_t cap,
                                              litryn_inspection_limits, litryn_native_inspection **,
                                              litryn_native_edit **);

/* Bytes of a publication packet's first unit: its identity and counts. */
#define LITRYN_NATIVE_PACKET_HEAD 160u

/* The publication packet: a unit of identity and counts, one of the written texts (what each counts
 * and its components), then for every page its own unit, and after it for each of its runs
 * (litryn_line_run) the run's unit and one of each of its lines. A line's unit has its records
 * relative to the line, a run's unit an entry for each of its lines relative to the run, and the
 * page's unit the numbers of each of its runs less those of the runs of its text before it. So a
 * run's units and its lines' are the same wherever it stands and whatever stands before it, and the
 * page's is the same wherever the page stands, unless a run on it follows its text's runs otherwise
 * than it did.
 *
 * Page p's own unit is the packet's (p + the runs before it + the lines before it)th after the
 * first two. */
size_t litryn_packet_page_unit(const litryn_page_rows *, size_t page);

typedef struct litryn_packet_bytes
{
    const unsigned char *data;
    size_t length;
} litryn_packet_bytes;

/* The units of a packet its caller has already, which are left out of its bytes. */
typedef struct litryn_packet_held
{
    /* One for each unit after the first two: how long it is, SIZE_MAX for one the caller has not.
     * What a run's or a line's unit holds must be what its records come to now. */
    const size_t *units;
    size_t count;
    /* For each page the unit its own is compared with where the caller says it has it: another
     * one is in the bytes after all. NULL: each it says it has is as it should be. */
    const litryn_packet_bytes *pages;
} litryn_packet_held;

/* What an encoding tells besides. Every part may be NULL. */
typedef struct litryn_packet_report
{
    bool *written; /* One for each page: whether its own unit is in the bytes. */
    /* It gains the encoding's work (stage_work.h), each unit a record: the packet's first unit, a
     * text, a component and any other unit encoded; a page's own unit compared; a page, a run, a
     * line and a unit left out read past. */
    litryn_stage_count *counted;
} litryn_packet_report;

/* `ends` receives ascending size_t end offsets of the units in the whole packet; the last is its
 * length. `out` has the units not `held` (NULL: every one), in order. No record of a page is read
 * all of whose runs and lines are held. A relative field that does not fit 32 bits refuses. */
litryn_result litryn_native_inspection_segments(litryn_allocator, const litryn_native_inspection *,
                                                const litryn_native_edit *,
                                                const litryn_packet_held *held, size_t cap,
                                                litryn_vector *out, litryn_vector *ends,
                                                litryn_packet_report *);
/* The same without the packet's first two units, which `ends` still counts: for units the caller
 * had and let go. */
litryn_result litryn_native_inspection_restore_units(litryn_allocator,
                                                     const litryn_native_inspection *,
                                                     const litryn_native_edit *,
                                                     const litryn_packet_held *held, size_t cap,
                                                     litryn_vector *out, litryn_vector *ends);
bool litryn_native_inspection_is_segmented(const void *, size_t);

/* What a reader keeps of a publication packet it read, to take runs of it for the next. */
typedef struct litryn_packet_runs litryn_packet_runs;
void litryn_packet_runs_destroy(litryn_packet_runs *);

/* The publication a reader holds: what one read gave it. */
typedef struct litryn_packet_base
{
    const litryn_native_inspection *inspection;
    const litryn_native_edit *edit;
    const litryn_packet_runs *runs;
} litryn_packet_base;

/* The indexes of a publication packet, and what is kept for the next. `taken`, an entry for each of
 * its runs (run_count; NULL with none: a complete packet), names the run of `base` that had the
 * very same units, whose bytes are left out: its records are that run's, their numbers from where
 * its page's unit says they start. SIZE_MAX: its units follow in the bytes. A run's records are
 * checked as the flat decoder checks a packet's; a run taken by its extents. The outcome is, field
 * for field, that of the complete packet; every output and the base are left as they are on
 * failure. The base may be destroyed afterwards: what is taken of it is shared. */
litryn_result litryn_native_inspection_read(litryn_allocator, const void *, size_t,
                                            const litryn_packet_base *base, const size_t *taken,
                                            size_t run_count, size_t cap, litryn_inspection_limits,
                                            litryn_native_inspection **, litryn_native_edit **,
                                            litryn_packet_runs **);
#endif
