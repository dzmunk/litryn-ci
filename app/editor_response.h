#ifndef LITRYN_EDITOR_RESPONSE_H
#define LITRYN_EDITOR_RESPONSE_H

#include "editor_session.h"
#include "problems_told.h"

/* Private wire writer. Borrowed session/report data stays owned by the caller;
 * this service neither commits source nor performs process or filesystem I/O. */
typedef bool (*litryn_editor_write_fn)(void *user, const void *bytes, size_t length);

/* What this host last received of complete sections, so a sections response carries only what
 * it lacks: LITRYNR1, the sections header with the wire's directory length in place of the
 * complete one's, the literal units in order, and the wire's directory (PUBLISHING "Update
 * transport"): a literal unit's entry as in the sections, and for each run of units the host
 * copies from consecutive units of its last sections one entry, its first six bytes holding 1 +
 * the index there of the run's first unit, its kind 0xFFFF and its length the run's unit count.
 * The transport is only an encoding: the host reconstructs identical sections.
 *
 * The sections are segments (litryn_live_snapshot.segments): a segment the host holds, the very
 * one sent before, is a run of its units there. Of the others, an entry standing for the same
 * bytes of the same unit as an entry of a segment sent before and no longer in the sections, or
 * for the same bytes (a packet unit by its unit alone), is that entry; the rest are literal. The
 * sent segments are held, so none of them is freed and made again while the host holds it; they are
 * their session's, so the transport is reset before that session is destroyed. `verify` also keeps
 * the whole sections and compares every reference byte for byte, counting mismatches; a mismatch
 * sends nothing. The wire (its header and directory, and the spans the response writes) lives only
 * while its response is written. */
typedef struct litryn_editor_section_span litryn_editor_section_span;

typedef struct litryn_editor_section_transport
{
    litryn_allocator allocator;
    /* The segments the host holds, each held, the index of each one's first unit there and
     * where its bytes begin, and a table of them by address (1 + the index, 0: none). */
    litryn_section_segment **sent;
    size_t *sent_first, *sent_at, *sent_table;
    size_t sent_count, sent_slots;
    unsigned char *last, *wire;
    size_t last_length, wire_capacity, wire_length;
    litryn_editor_section_span *spans; /* What the response writes, in order. */
    size_t span_count, span_capacity;
    size_t wire_entries; /* The wire's directory entries: literal units and runs. */
    /* Of the last wire: its literal units and their bytes, by kind (the directory's, 0 to 5). */
    size_t literal_units[6], literal_bytes[6];
    bool held, verify;
    size_t verify_failures;
} litryn_editor_section_transport;

litryn_result litryn_editor_section_transport_init(litryn_editor_section_transport *,
                                                   litryn_allocator);
void litryn_editor_section_transport_destroy(litryn_editor_section_transport *);
/* Holds no sections, so the next are sent whole: for a new session (an Open), whose sections
 * publications are numbered from the start again, so that a generation it reaches is never taken
 * for the one the held sections are of. */
void litryn_editor_section_transport_reset(litryn_editor_section_transport *);

/* The source, projection, atoms and problems the host last received (EDITOR_APP "Source
 * replacements"). Once the host asks for replacements, a response carries of its source and
 * projection only what lies between the bytes it shares at the start and the end with the last
 * response's, the projection's kept parts on character boundaries, of its atoms only those between
 * the ones the last response's list shares at its start and, moved by the change in length, at its
 * end, and of its problems only the changes; the host rebuilds all four exactly. A response is
 * whole when nothing is held (the first one, or after the held copy could not be made). */
typedef struct litryn_editor_source_transport
{
    litryn_allocator allocator;
    unsigned char *source, *projection;
    size_t source_length, source_capacity, projection_length, projection_capacity;
    litryn_source_projection_atom *atoms;
    size_t atom_count, atom_capacity, units;
    litryn_problems_told problems;
    bool replaces, held;
} litryn_editor_source_transport;

litryn_result litryn_editor_source_transport_init(litryn_editor_source_transport *,
                                                  litryn_allocator);
void litryn_editor_source_transport_destroy(litryn_editor_source_transport *);

/* One operation's response, its sections through this transport for a sections operation; NULL
 * sends them whole. */
bool litryn_editor_write_sections_response(
    litryn_editor_session *session, litryn_u64 operation, litryn_u64 document, litryn_result result,
    const litryn_editor_receipt *receipt, const litryn_live_report *report, bool paint,
    size_t live_bytes, size_t peak_bytes, const void *clipboard, size_t clipboard_length,
    const litryn_live_resource *resource, const litryn_vector *facts,
    const litryn_native_preflight *preflight, const litryn_vector *proof,
    litryn_editor_section_transport *transport, litryn_editor_source_transport *sources,
    litryn_editor_write_fn write, void *user);

#endif
