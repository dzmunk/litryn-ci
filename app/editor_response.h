#ifndef LITRYN_EDITOR_RESPONSE_H
#define LITRYN_EDITOR_RESPONSE_H

#include "editor_session.h"

/* Private wire writer. Borrowed session/report data stays owned by the caller;
 * this service neither commits source nor performs process or filesystem I/O. */
typedef bool (*litryn_editor_write_fn)(void *user, const void *bytes, size_t length);

/* What this host last received of complete sections, so a sections response carries only
 * units the publication did not state equal to a unit of the last one: LITRYNR1, the sections
 * header with the wire's directory length in place of the complete one's, the literal units in
 * order, and the wire's directory (PUBLISHING "Update transport"): a literal unit's entry
 * as in the sections, and for each run of units the host copies from consecutive units of its
 * last sections one entry, its first six bytes holding 1 + the index there of the run's first
 * unit, its kind 0xFFFF and its length the run's unit count. The transport is only an encoding:
 * the host reconstructs identical sections. */
/* What the host last received: that sections' directory and its sections generation. A unit the
 * publication marks as equal to the previous one's of its kind (litryn_live_snapshot.unit_reuse:
 * the outline definitions, a page's paint, a packet or a snapshot unit) is sent as a reference
 * by kind and ordinal; a plain (kind 0) unit or the page table equal to the held one at its ordinal
 * from the start or the end is sent as a reference to it. `verify` also keeps the whole sections
 * and compares every reference byte for byte, counting mismatches; a mismatch sends the response
 * whole. The wire (its header and directory; literal units are written from the sections
 * themselves) lives only while its response is written. */
typedef struct litryn_editor_section_transport
{
    litryn_allocator allocator;
    unsigned char *directory, *last, *wire;
    size_t directory_length, last_length, wire_capacity, wire_length;
    /* The held sections' kind 0 units (header, section tags and other plain parts), in order,
     * then their page table (kind 4): a unit of the next sections equal to one of its kind at its
     * ordinal, from the start or the end, is sent as a reference to it. */
    unsigned char *plain;
    size_t plain_length;
    size_t *matches, match_count; /* The wire's references, by the sections' directory entry. */
    size_t wire_entries;          /* The wire's directory entries: literal units and runs. */
    litryn_u64 generation;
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

/* The source, projection and atoms the host last received (EDITOR_APP "Source replacements").
 * Once the host asks for replacements, a response carries of its source and projection only what
 * lies between the bytes it shares at the start and the end with the last response's, the
 * projection's kept parts on character boundaries, and of its atoms only those between the ones
 * the last response's list shares at its start and, moved by the change in length, at its end;
 * the host rebuilds all three exactly. A response is whole when nothing is held (the first one,
 * or after the held copy could not be made). */
typedef struct litryn_editor_source_transport
{
    litryn_allocator allocator;
    unsigned char *source, *projection;
    size_t source_length, source_capacity, projection_length, projection_capacity;
    litryn_source_projection_atom *atoms;
    size_t atom_count, atom_capacity, units;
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
