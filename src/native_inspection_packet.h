#ifndef LITRYN_NATIVE_INSPECTION_PACKET_H
#define LITRYN_NATIVE_INSPECTION_PACKET_H
#include "litryn/vector.h"
#include "native_edit.h"
#include "stage_work.h"

/* Private version 14 little-endian transport. No native structures or pointers
 * cross this boundary. Both operations preserve outputs on every failure.
 * packet_bytes bounds transport; storage_bytes includes decoder staging overlap. */
/* Visits the identical checked v12 byte stream in bounded temporary records.
 * Callback bytes are borrowed only during the call; callbacks must not mutate
 * or destroy either input owner. No allocation or query-index
 * construction. Failure leaves length unchanged; callbacks may have observed a
 * prefix and must stage their own output. */
typedef litryn_result (*litryn_native_packet_visitor)(void *, const unsigned char *, size_t);
litryn_result litryn_native_inspection_encode(litryn_allocator, const litryn_native_inspection *,
                                              const litryn_native_edit *, size_t cap,
                                              litryn_vector *);
litryn_result litryn_native_inspection_decode(litryn_allocator, const void *, size_t, size_t cap,
                                              litryn_inspection_limits, litryn_native_inspection **,
                                              litryn_native_edit **);

/* Publication wire form (packet v19, OUTPUT): the flat v16 records grouped by page
 * and line. Each page has a head unit (its box, its bindings as differences from the previous
 * page's, its runs' relative to them and, per line, its line box, the extent of its records, the
 * bases its numbers are relative to and its counts), then a unit per line holding that line's
 * regions, contributors and cells relative to its extent and bases, so a line keeps its bytes
 * wherever it stands and a page moved alike its head unless the page before moved otherwise.
 * `flatten` rebinds every field and yields exactly the bytes `encode` produces, which then pass
 * the ordinary complete decoder.
 *
 * `ends` receives ascending size_t end offsets of the transport units: the packet's head (identity
 * and counts), components, then per page its head unit and each of its line units. Failure leaves
 * both outputs unchanged. `cap` bounds the equivalent flat packet, so admission is identical to
 * v14. A relative field that does not fit 32 bits, or a page's binding whose difference from the
 * previous page's does not fit 64 signed bits, refuses. A page whose `kept` entry has a count is
 * left out of `out`, for a caller that already holds that page's units (equal because its records
 * are): the entry gives their lengths, head first then each line's, and no record of the page is
 * read. Its head unit is in `out` after all when its bindings differ from those of the head the
 * entry gives (or it gives none): that head with these bindings (or one made from its records).
 * `ends` stay the units' offsets in the whole packet (the last is its length); `out` holds the
 * other units in order. NULL encodes every page. Likewise a line whose `kept_lines` entry is not
 * SIZE_MAX (indexed by line; NULL: none) has its unit left out, that entry being its length: its
 * head entry is still made from its records. */
/* Bytes of a publication packet's head unit: its identity, counts and lengths. */
#define LITRYN_NATIVE_PACKET_HEAD 152u

typedef struct litryn_packet_kept
{
    const size_t *lengths;
    size_t count;
    /* Whether runs is the page's reading-order runs (its head unit's, litryn_native_packet_head):
     * then, framed, its lines are found from count and its runs from this, no line read. */
    bool counted;
    size_t runs;
    /* The bytes of its head unit (lengths[0] of them); NULL: not at hand. */
    const unsigned char *head;
    /* Without `head`: the bindings that head held (litryn_packet_pages.bindings), compared with
     * the page's now; NULL: not at hand, and the head is made again. */
    const unsigned char *bindings;
    size_t bindings_length;
} litryn_packet_kept;

/* Where an encoding put each page: `first` (pages + 1 entries) receives each page's first unit
 * counted after the packet's head and component units, the last entry their count; `written`
 * (pages entries) whether a kept page's head unit is in `out`. Either may be NULL. */
typedef struct litryn_packet_pages
{
    size_t *first;
    bool *written;
    /* When not NULL: every page's bindings as its head holds them, the page's then its runs', one
     * page after another (LITRYN_NATIVE_PACKET_BINDINGS bytes and LITRYN_NATIVE_PACKET_RUN a run),
     * and `binding_ends` (pages entries, given with it) each page's end among them; what a holder
     * of the units keeps when it lets their bytes go. Unspecified after a failure. */
    litryn_vector *bindings;
    size_t *binding_ends;
    /* When not NULL, it gains the encoding's work (stage_work.h), each unit a record: the fixed
     * head, a component, a page's head and a line's unit encoded; a kept head's bindings compared;
     * a page or line read past (measured, its runs or kept lengths walked) without encoding, and
     * each page entry a line box's lookup read past (litryn_page_lines_find). */
    litryn_stage_count *counted;
} litryn_packet_pages;

/* A page's bindings in its head: the page's, then LITRYN_NATIVE_PACKET_RUN bytes per run. */
#define LITRYN_NATIVE_PACKET_BINDINGS 48u
#define LITRYN_NATIVE_PACKET_RUN 48u

/* A page head unit's lines and reading-order runs; false when it is too short to hold them. */
bool litryn_native_packet_head(const unsigned char *head, size_t length, size_t *lines,
                               size_t *runs);

/* Whether two page head units are the same but for their bindings (the page's, from the previous
 * page's, and its runs'): the same box, counts, run lengths and lines, wherever the page stands. */
bool litryn_native_packet_heads_alike(const unsigned char *a, size_t a_length,
                                      const unsigned char *b, size_t b_length);

litryn_result litryn_native_inspection_segments(litryn_allocator, const litryn_native_inspection *,
                                                const litryn_native_edit *,
                                                const litryn_packet_kept *kept,
                                                const size_t *kept_lines, size_t cap,
                                                litryn_vector *out, litryn_vector *ends,
                                                litryn_packet_pages *pages);
/* Restore only page and line units of a packet whose head and component units are
 * already held. The same encoder and cap, and the same ends in the full packet, but out
 * omits those first two units as well as each kept page and kept line. The optional
 * lines array has one entry per line as in kept_lines above. A kept page supplies lengths
 * only, and is read only for its bindings, which the next page's head is relative to. */
litryn_result litryn_native_inspection_restore_units(litryn_allocator,
                                                     const litryn_native_inspection *,
                                                     const litryn_native_edit *,
                                                     const litryn_packet_kept *kept, size_t pages,
                                                     litryn_packet_kept lines, size_t cap,
                                                     litryn_vector *out, litryn_vector *ends);
bool litryn_native_inspection_is_segmented(const void *, size_t);
/* Oracle: the flat packet a segmented one stands for, rebuilt whole without the kept pages and
 * lines a decode reuses; it equals litryn_native_inspection_encode's packet. */
litryn_result litryn_native_inspection_flatten(litryn_allocator, const void *, size_t, size_t cap,
                                               litryn_vector *flat);

/* What a reader keeps of a publication packet it decoded, to decode the next packet's changed
 * lines only (OUTPUT, changed-page loads): each page's and line's place, each line's
 * head and the segments each page's records became. */
typedef struct litryn_native_inspection_pages litryn_native_inspection_pages;
void litryn_native_inspection_pages_destroy(litryn_native_inspection_pages *);
/* A publication packet (v19) decoded as flatten then decode would, and its pages recorded. */
litryn_result litryn_native_inspection_decode_publication(litryn_allocator, const void *, size_t,
                                                          size_t cap, litryn_inspection_limits,
                                                          litryn_native_inspection **,
                                                          litryn_native_edit **,
                                                          litryn_native_inspection_pages **);
/* A publication packet whose reused lines' units are left out of the bytes: every head unit
 * remains, and reused[i] names the line of the base (decoded with base_pages, base and
 * base_edit) whose unit had line i's very bytes, or SIZE_MAX for a line whose unit follows its
 * page's head (after the earlier such lines of the page). A page all of whose lines are one base
 * page's in order, with the same geometry and its bindings moved alike, takes that page's chunks
 * moved by the new bindings. Any other page is made whole: each line from its unit, or from its
 * base line's records moved to the new head's extent and bases (the unit being the same, so are
 * their relative fields), then read and checked as the flat decoder checks a packet. Both indexes
 * are then assembled from the chunks, the reused ones checked by extent as assembly does.
 * Deferred limits only: the indexes only user actions read are built when asked. Equal, field
 * for field, to decoding the complete packet: the reader's verify route encodes both and
 * compares the bytes. Failure leaves every output and the base unchanged. */
litryn_result litryn_native_inspection_decode_changed(
    litryn_allocator, const void *, size_t, const size_t *reused, size_t line_count,
    const litryn_native_inspection_pages *base_pages, const litryn_native_inspection *base,
    const litryn_native_edit *base_edit, size_t cap, litryn_inspection_limits,
    litryn_native_inspection **, litryn_native_edit **, litryn_native_inspection_pages **);
#endif
