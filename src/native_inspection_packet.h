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
 * Its writer gives any of it: the packet's length and first two units, a page's units by what they
 * are made from, one unit's bytes. It borrows both indexes until it is closed. Opening it reads no
 * record; a page's are read when it is asked for. A relative field that does not fit 32 bits
 * refuses. */
typedef struct litryn_packet_writer litryn_packet_writer;

/* A line of a page: how long its unit is, and what tells it, `named`: lines of the same two names,
 * those of its records in either index (litryn_record_line_name; zero where it has none), have the
 * same unit in any publication of the session. */
typedef struct litryn_packet_line
{
    size_t length;
    litryn_u64 name[2];
    bool named;
} litryn_packet_line;

/* A run of a page: how long its unit is, and its word: runs of the same word have the same units,
 * their lines' too, in any publication of the session. Empty: it has none. Its lines are the page's
 * from `first` on. */
typedef struct litryn_packet_run
{
    size_t length;
    const unsigned char *word;
    size_t word_length;
    size_t first, count;
} litryn_packet_run;

/* A page: its own unit, its runs and its lines. */
typedef struct litryn_packet_page
{
    const unsigned char *own;
    size_t own_length;
    const litryn_packet_run *runs;
    size_t run_count;
    const litryn_packet_line *lines;
    size_t line_count;
} litryn_packet_page;

/* The packet: its length, its first unit (LITRYN_NATIVE_PACKET_HEAD bytes) and after it the second,
 * `texts` bytes; and every page's name, one after another, up to name_ends[page]: its own unit and
 * its runs' words, so that pages of one name have the same units, those in it. An empty one: a run
 * of the page has no word. All lasts until the writer is closed. */
typedef struct litryn_packet_writing
{
    size_t length;
    const unsigned char *head;
    size_t texts;
    size_t pages;
    const unsigned char *names;
    const size_t *name_ends;
} litryn_packet_writing;

/* Optional `counted` gains the opening's work (stage_work.h): a page and a run read past, the first
 * unit, a text and a component encoded. */
litryn_result litryn_packet_writer_open(litryn_allocator, const litryn_native_inspection *,
                                        const litryn_native_edit *, size_t cap,
                                        litryn_stage_count *counted, litryn_packet_writer **);
/* NULL is ignored. */
void litryn_packet_writer_close(litryn_packet_writer *);
litryn_packet_writing litryn_packet_writer_get(const litryn_packet_writer *);
/* What it gives lasts until another page or one of another page's units is asked for. */
litryn_result litryn_packet_writer_page(litryn_packet_writer *, size_t page, litryn_packet_page *);
/* The bytes of a page's unit `unit`: 0 is its own, then come each run's and its lines'. They last
 * until the next call for a page or a unit. */
litryn_result litryn_packet_writer_unit(litryn_packet_writer *, size_t page, size_t unit,
                                        const unsigned char **bytes, size_t *length);
/* The packet whole: `ends` receives ascending size_t end offsets of its units; the last is its
 * length. */
litryn_result litryn_packet_writer_whole(litryn_packet_writer *, litryn_vector *out,
                                         litryn_vector *ends);
/* The same of a writer opened for it alone. */
litryn_result litryn_native_inspection_segments(litryn_allocator, const litryn_native_inspection *,
                                                const litryn_native_edit *, size_t cap,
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
