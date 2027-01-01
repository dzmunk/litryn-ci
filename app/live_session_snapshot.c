/* The bytes of the publication a session has adopted or is preparing. Inspection reads
 * only the adopted one, by its publication id, even after the next source edit. */
#include "live_session_internal.h"

litryn_result litryn_live_snapshot_get(const litryn_live_session *s, bool candidate,
                                       litryn_live_snapshot *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const snapshot *p = candidate ? &s->candidate : &s->good;
    if (!p->info.publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = p->info;
    return LITRYN_OK;
}

void litryn_live_release_paint(litryn_live_session *s)
{
    if (!s)
    {
        return;
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_native_publication_release_html(s->good.complete);
#endif
    litryn_vector_destroy(&s->good.native.html);
    s->good.info.html = NULL;
    s->good.info.html_length = 0;
    litryn_vector_destroy(&s->good.pieces);
    s->good.info.pieces = NULL;
    s->good.info.piece_count = s->good.info.sections_length = 0;
    s->good.info.segments = NULL;
    s->good.info.segment_count = 0;
}

static litryn_result entry_bytes(snapshot *p, const litryn_section_segment *segment, size_t entry,
                                 const unsigned char **bytes)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return p->complete && p->info.segment_count
               ? litryn_native_publication_entry_bytes(p->complete, segment, entry, bytes)
               : LITRYN_ERROR_INVALID_ARGUMENT;
#else
    (void)p;
    (void)segment;
    (void)entry;
    (void)bytes;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}

litryn_result litryn_live_entry_bytes(litryn_live_session *s, const litryn_section_segment *segment,
                                      size_t entry, const unsigned char **bytes)
{
    return s ? entry_bytes(&s->good, segment, entry, bytes) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_live_snapshot_entry_bytes(const litryn_live_snapshot *snap,
                                               const litryn_section_segment *segment, size_t entry,
                                               const unsigned char **bytes)
{
    litryn_live_session *s = snap ? snap->owner : NULL;
    /* By its publication's id, which no later publication of the session takes again. */
    snapshot *p = !s || !snap->segments || !snap->publication          ? NULL
                  : snap->publication == s->good.info.publication      ? &s->good
                  : snap->publication == s->candidate.info.publication ? &s->candidate
                                                                       : NULL;
    return p ? entry_bytes(p, segment, entry, bytes) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_live_inspection(litryn_live_session *s, litryn_u64 publication, size_t cap,
                                     litryn_vector *out)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return s && s->good.complete && publication && s->good.info.publication == publication
               ? litryn_native_publication_inspection(s->good.complete, s->allocator, cap, out)
               : LITRYN_ERROR_INVALID_ARGUMENT;
#else
    (void)s;
    (void)publication;
    (void)cap;
    (void)out;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}
