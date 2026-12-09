#ifndef LITRYN_EDITOR_RESPONSE_H
#define LITRYN_EDITOR_RESPONSE_H

#include "editor_session.h"

/* Private wire writer. Borrowed session/report data stays owned by the caller;
 * this service neither commits source nor performs process or filesystem I/O. */
typedef bool (*litryn_editor_write_fn)(void *user, const void *bytes, size_t length);

/* What this host last received of complete sections, so a sections response carries only
 * units whose bytes equal no aligned unit of the last one: LITRYNR1, the sections header,
 * the literal units in order, and the directory with the first six bytes of a kind holding
 * 1 + the index of the unit the host copies from its last sections. Units of a kind align
 * by common prefix, then common suffix, then position, by exact bytes. The transport is
 * only an encoding: the host reconstructs identical sections. */
/* What the host last received: that sections' directory, its snapshot units concatenated in
 * order and its sections generation. A page's paint or packed packet unit the publication marks
 * as equal to the previous one's is sent as a reference by kind and ordinal; snapshot units are
 * compared with the kept ones. `verify` also keeps the whole sections and compares every
 * reference byte for byte, counting mismatches; a mismatch sends the response whole. The wire
 * (its header and directory; literal units are written from the sections themselves) lives
 * only while its response is written. */
typedef struct litryn_editor_section_transport
{
    litryn_allocator allocator;
    unsigned char *directory, *snapshots, *last, *wire;
    size_t directory_length, snapshots_length, last_length, wire_capacity, wire_length;
    size_t *matches, match_count; /* The wire's references, by directory entry. */
    litryn_u64 generation;
    bool held, verify;
    size_t verify_failures;
} litryn_editor_section_transport;

litryn_result litryn_editor_section_transport_init(litryn_editor_section_transport *,
                                                   litryn_allocator);
void litryn_editor_section_transport_destroy(litryn_editor_section_transport *);

/* The same response with this transport for a sections operation. NULL sends them whole. */
bool litryn_editor_write_sections_response(
    litryn_editor_session *session, litryn_u64 operation, litryn_u64 document, litryn_result result,
    const litryn_editor_receipt *receipt, const litryn_live_report *report, bool paint,
    size_t live_bytes, size_t peak_bytes, const void *clipboard, size_t clipboard_length,
    const litryn_live_resource *resource, const litryn_vector *facts,
    const litryn_native_preflight *preflight, const litryn_vector *proof,
    litryn_editor_section_transport *transport, litryn_editor_write_fn write, void *user);
bool litryn_editor_write_response(litryn_editor_session *session, litryn_u64 operation,
                                  litryn_u64 document, litryn_result result,
                                  const litryn_editor_receipt *receipt,
                                  const litryn_live_report *report, bool paint, size_t live_bytes,
                                  size_t peak_bytes, const void *clipboard, size_t clipboard_length,
                                  const litryn_live_resource *resource, const litryn_vector *facts,
                                  const litryn_native_preflight *preflight,
                                  const litryn_vector *proof, litryn_editor_write_fn write,
                                  void *user);

#endif
