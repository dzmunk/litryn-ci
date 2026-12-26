/* The publication's output: the retention kept between publications, the reuse of the last
 * output's source, snapshot, units and paint, the serialization and its cold check. */
#include "native_inspection_packet.h"
#include "native_publication_internal.h"
#include "native_timing.h"
#include "snapshot_source.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct litryn_publication_retention
{
    litryn_allocator allocator;
    size_t reused_paint, reused_packet;
    /* The last publication's pages, and its packet; NULL for none. A pending page is painted as it
     * last was, but its lines are in no packet (PUBLISHING "Pending pages"): while there are any,
     * the last whole publication's packet too, where a completion finds most of its lines. */
    litryn_page_body *body;
    litryn_page_packet *packet, *whole;
    /* What else that publication's sections were made of, each segment held: a stretch of the next
     * one's equal to one of them is that segment (segments_make). */
    litryn_vector segments;
    size_t html_length; /* The last publication's, the next one's expected size. */
    /* The source units belong to the revision which supplied the cuts. */
    litryn_snapshot_source source;
};

/* The SVG writer's call-boundary stages, into the request's serialization profile. */
static void svg_stage(void *user, unsigned stage)
{
    litryn_serialization_svg(user, stage);
}

static litryn_u64 be64_field(const unsigned char *p)
{
    litryn_u64 value = 0;
    for (size_t k = 0; k < 8; ++k)
    {
        value = (value << 8) | p[k];
    }
    return value;
}

litryn_result litryn_publication_retention_create(litryn_allocator a,
                                                  litryn_publication_retention **out)
{
    if (!out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publication_retention *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_publication_retention), (void **)&r));
    *r = (litryn_publication_retention){.allocator = a};
    *out = r;
    return LITRYN_OK;
}

/* Drops each segment a list holds and empties it. */
static void segments_drop(litryn_vector *list)
{
    litryn_section_segment **s = list->data;
    for (size_t i = 0; i < list->length; ++i)
    {
        litryn_section_segment_drop(s[i]);
    }
    list->length = 0;
}

void litryn_publication_retention_destroy(litryn_publication_retention *r)
{
    if (r)
    {
        litryn_page_body_drop(r->body);
        litryn_page_packet_drop(r->packet);
        litryn_page_packet_drop(r->whole);
        litryn_snapshot_source_drop(r->allocator, &r->source);
        segments_drop(&r->segments);
        litryn_vector_destroy(&r->segments);
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_publication_retention));
    }
}

void litryn_publication_retention_reused(const litryn_publication_retention *r, size_t *paint,
                                         size_t *packet)
{
    *paint = r ? r->reused_paint : 0;
    *packet = r ? r->reused_packet : 0;
}

void litryn_native_publication_retain(litryn_native_publication *p, litryn_publication_retention *r,
                                      litryn_publication_reuse reuse)
{
    p->retention = reuse == LITRYN_PUBLICATION_REUSE_OFF ? NULL : r;
    p->reuse = reuse;
}

void litryn_native_publication_one_buffer(litryn_native_publication *p, bool one)
{
    if (p)
    {
        p->one_buffer = one;
    }
}

void litryn_native_publication_flat_snapshot(litryn_native_publication *p, bool flat)
{
    p->flat_snapshot = flat;
}

void litryn_native_publication_glyph_runs(litryn_native_publication *p, bool runs)
{
    p->glyph_runs = runs;
}

/* The next publication's pages are made from these; `stopped`: some are pending. */
static void retention_pages(litryn_publication_retention *r, litryn_page_body *body,
                            litryn_page_packet *packet, bool stopped)
{
    litryn_page_body_drop(r->body);
    r->body = litryn_page_body_hold(body);
    litryn_page_packet_drop(r->packet);
    r->packet = litryn_page_packet_hold(packet);
    if (!stopped)
    {
        litryn_page_packet_drop(r->whole);
        r->whole = litryn_page_packet_hold(packet);
    }
}

/* Releases an output's pieces and its held buffers. */
static void pieces_release(litryn_vector *pieces, litryn_vector *held)
{
    litryn_vector *buffers = held->data;
    for (size_t i = 0; i < held->length; ++i)
    {
        litryn_vector_destroy(&buffers[i]);
    }
    litryn_vector_destroy(held);
    litryn_vector_destroy(pieces);
}

/* A unit made for output bytes at a logical offset, for the snapshot units of this publication. */
typedef litryn_snapshot_made made_unit;

static int made_order(const void *x, const void *y)
{
    const size_t a = ((const made_unit *)x)->at;
    const size_t b = ((const made_unit *)y)->at;
    return (a > b) - (a < b);
}

/* The longest a segment is, in entries holding bytes of a unit. */
#define SEGMENT_MOST 256u

/* Where a segment ends: after an entry whose bytes are a unit's and whose kind, length and offset
 * there hash to one value in sixteen, so a stretch of the last sections' entries standing for the
 * same bytes of the same units ends where it ended there, in every process alike; and at the end
 * of each section. */
static bool segment_cut(const litryn_section_entry *e)
{
    const litryn_u64 h =
        ((litryn_u64)e->kind << 56 ^ (litryn_u64)e->length ^ (litryn_u64)e->offset << 28) *
        0x9E3779B97F4A7C15u;
    return e->unit && (h >> 60) == 0;
}

/* Whether a run of referred snapshot units may be taken as segment s: each entry a whole unit of
 * kind 3, no bytes of its own, and a cut after its last entry that any start makes. */
static bool run_whole(const litryn_section_segment *s)
{
    bool whole =
        s->count && !s->own && (segment_cut(&s->entries[s->count - 1]) || s->count >= SEGMENT_MOST);
    for (size_t k = 0; whole && k < s->count; ++k)
    {
        const litryn_section_entry *e = &s->entries[k];
        whole = e->kind == 3 && e->unit && !e->offset && e->length && e->length == e->unit->length;
    }
    return whole;
}

/* The last list's segments a run of referred snapshot units may be taken as
 * (litryn_section_runs, run_whole). *table (of runs->slots) is the caller's to free; none
 * qualifying leaves it NULL. */
static litryn_result runs_make(litryn_allocator a, const litryn_vector *last,
                               litryn_section_runs *runs, size_t **table)
{
    litryn_section_segment *const *list = last->data;
    size_t count = 0;
    for (size_t i = 0; i < last->length; ++i)
    {
        count += run_whole(list[i]);
    }
    *table = NULL;
    *runs = (litryn_section_runs){.segments = list};
    if (!count)
    {
        return LITRYN_OK;
    }
    size_t slots = 16;
    while (slots < 2 * count && slots <= SIZE_MAX / 4 / sizeof(size_t))
    {
        slots *= 2;
    }
    litryn_result r = litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)table);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(*table, 0, slots * sizeof(size_t));
    for (size_t i = 0; i < last->length; ++i)
    {
        const litryn_section_segment *s = list[i];
        if (run_whole(s))
        {
            size_t at = litryn_section_run_slot(s->entries[0].unit, slots);
            while ((*table)[at])
            {
                at = (at + 1) & (slots - 1);
            }
            (*table)[at] = i + 1;
        }
    }
    runs->table = *table;
    runs->slots = slots;
    return LITRYN_OK;
}

/* Finds, among the last list (by hash, `table` of `slots` holding 1 + its index), a segment equal
 * to these entries and own bytes. */
static litryn_section_segment *segment_find(const litryn_vector *last, const size_t *table,
                                            size_t slots, litryn_u64 hash,
                                            const litryn_section_entry *entries, size_t count,
                                            const unsigned char *bytes, size_t own)
{
    litryn_section_segment *const *held = last->data;
    for (size_t at = (size_t)hash & (slots - 1); table && table[at]; at = (at + 1) & (slots - 1))
    {
        litryn_section_segment *s = held[table[at] - 1];
        if (s->hash != hash || s->count != count || s->own != own ||
            (own && memcmp(litryn_section_segment_bytes(s), bytes, own)))
        {
            continue;
        }
        size_t k = 0;
        while (k < count && s->entries[k].unit == entries[k].unit &&
               s->entries[k].offset == entries[k].offset &&
               s->entries[k].length == entries[k].length && s->entries[k].kind == entries[k].kind)
        {
            ++k;
        }
        if (k == count)
        {
            return s;
        }
    }
    return NULL;
}

/* The making of segments: the entries pending since the last cut, their own bytes and hash. */
typedef struct segment_maker
{
    litryn_allocator keep;
    const litryn_vector *last;
    const size_t *table;
    size_t slots;
    litryn_vector pending, own;
    size_t held_units;
    litryn_u64 hash;
    litryn_vector *out, *rest;
} segment_maker;

/* One more segment, of no list: with a reference in either list. */
static litryn_result segment_put(segment_maker *m, litryn_section_segment *s)
{
    litryn_vector *const lists[] = {m->out, m->rest};
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        r = litryn_vector_push(lists[k], &s, sizeof(s));
        if (r == LITRYN_OK)
        {
            litryn_section_segment_hold(s);
        }
    }
    return r;
}

/* The pending entries made a segment, the last list's equal one where there is one. */
static litryn_result segment_close(segment_maker *m)
{
    if (!m->pending.length)
    {
        return LITRYN_OK;
    }
    const litryn_section_entry *list = m->pending.data;
    const litryn_u64 hash = litryn_section_hash_mix(m->hash, m->pending.length);
    litryn_section_segment *s = segment_find(m->last, m->table, m->slots, hash, list,
                                             m->pending.length, m->own.data, m->own.length);
    litryn_result r = LITRYN_OK;
    if (s)
    {
        r = segment_put(m, s);
    }
    else
    {
        r = litryn_section_segment_create(m->keep, list, m->pending.length, m->own.data,
                                          m->own.length, &s);
        r = r == LITRYN_OK ? segment_put(m, s) : r;
        litryn_section_segment_drop(s);
    }
    m->pending.length = 0;
    m->own.length = 0;
    m->held_units = 0;
    m->hash = 0;
    return r;
}

/* An entry after those pending; a segment ends after it at a cut. */
static litryn_result segment_entry(segment_maker *m, const litryn_section_entry *e)
{
    m->held_units += e->unit != NULL;
    m->hash = litryn_section_entry_hash(m->hash, e, m->own.data);
    TRY(litryn_vector_push(&m->pending, e, sizeof(*e)));
    return segment_cut(e) || m->held_units >= SEGMENT_MOST ? segment_close(m) : LITRYN_OK;
}

/* The pieces before and at a logical offset: piece k the first ending after it (or a piece of no
 * bytes at it), `outside` the bytes of those before k. */
typedef struct piece_cursor
{
    const litryn_section_piece *piece;
    size_t count, k, outside;
} piece_cursor;

static void piece_seek(piece_cursor *c, size_t at)
{
    while (c->k < c->count && c->piece[c->k].at + c->piece[c->k].length <= at &&
           !(c->piece[c->k].at == at && !c->piece[c->k].length))
    {
        c->outside += c->piece[c->k].length;
        ++c->k;
    }
}

/* The pieces standing at `*at` that have no directory entries, and `*at` after them: a list's
 * segments as they are; of a run, its segment where the last cut is here, else its entries. */
static litryn_result segments_taken(segment_maker *m, piece_cursor *c, size_t *at)
{
    for (; c->k < c->count && c->piece[c->k].at == *at &&
           (c->piece[c->k].kind == LITRYN_SECTION_LIST_PIECE ||
            c->piece[c->k].kind == LITRYN_SECTION_RUN_PIECE);
         ++c->k)
    {
        const litryn_section_piece *piece = &c->piece[c->k];
        const litryn_section_segment *s = piece->segment;
        if (piece->list)
        {
            TRY(segment_close(m));
            const litryn_section_list *list = piece->list;
            TRY(litryn_vector_append(m->out, list->segments, list->count));
            for (size_t k = 0; k < list->count; ++k)
            {
                litryn_section_segment_hold(list->segments[k]);
            }
        }
        else if (!s || s->length != piece->length || s->own || !s->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (!m->pending.length)
        {
            TRY(segment_put(m, piece->segment));
        }
        else
        {
            for (size_t k = 0; k < s->count; ++k)
            {
                TRY(segment_entry(m, &s->entries[k]));
            }
        }
        *at += piece->length;
        c->outside += piece->length;
    }
    return LITRYN_OK;
}

/* What segments_make reads of an output: its bytes less the pieces, its directory, and where its
 * body, its snapshot and its packet end. */
typedef struct sections_read
{
    const unsigned char *bytes, *directory;
    size_t length, entries, ends[3];
} sections_read;

static litryn_result sections_of(const litryn_vector *html, sections_read *out)
{
    const unsigned char *bytes = html->data;
    if (html->length < LITRYN_SECTIONS_HEADER || memcmp(bytes, "LITRYNU3", 8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t directory = (size_t)be64_field(bytes + 40);
    if (directory % LITRYN_SECTIONS_ENTRY || directory > html->length - LITRYN_SECTIONS_HEADER)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (sections_read){.bytes = bytes,
                           .directory = bytes + html->length - directory,
                           .length = html->length,
                           .entries = directory / LITRYN_SECTIONS_ENTRY};
    size_t end = LITRYN_SECTIONS_HEADER;
    for (size_t k = 0; k < 3; ++k)
    {
        end += (size_t)be64_field(bytes + 8 + 8 * k);
        out->ends[k] = end;
    }
    return LITRYN_OK;
}

/* The entry of `kind` and `length` at `at`: of a piece's unit, of one made of those bytes, else its
 * bytes copied as the segment's own. A unit of the publication's own allocator `a`, which lives no
 * longer than it, is copied too where the segments are kept beyond it. */
static litryn_result entry_read(segment_maker *m, litryn_allocator a, const sections_read *html,
                                const piece_cursor *c, const made_unit *made, size_t at,
                                litryn_section_entry *e)
{
    const size_t length = e->length;
    const litryn_section_piece *piece = c->k < c->count ? &c->piece[c->k] : NULL;
    const unsigned char *bytes = NULL;
    if (length && piece && piece->at <= at)
    {
        /* Within a piece: its unit's bytes. */
        if (!piece->held || at - piece->at > piece->length ||
            length > piece->length - (at - piece->at))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        e->unit = piece->held;
        e->offset = at - piece->at;
    }
    else if (length && made)
    {
        e->unit = made->unit;
    }
    if (e->unit &&
        (e->unit->allocator.user != a.user || e->unit->allocator.allocate != a.allocate ||
         (m->keep.user == a.user && m->keep.allocate == a.allocate)))
    {
        return LITRYN_OK;
    }
    if (e->unit)
    {
        bytes = litryn_section_unit_bytes(e->unit);
        bytes = bytes ? bytes + e->offset : NULL;
    }
    else if (length &&
             ((piece && piece->at < at + length) || at < c->outside ||
              at - c->outside > html->length || length > html->length - (at - c->outside)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else
    {
        bytes = html->bytes + (at - c->outside); /* In the buffer between pieces. */
    }
    if (!bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *e = (litryn_section_entry){.kind = e->kind, .length = length, .offset = m->own.length};
    return litryn_vector_append(&m->own, bytes, length);
}

static litryn_result segments_read(segment_maker *m, litryn_allocator a, const sections_read *html,
                                   const litryn_vector *pieces, const litryn_vector *made)
{
    piece_cursor c = {pieces->data, pieces->length, 0, 0};
    const made_unit *unit = made->data;
    size_t next = 0; /* The made unit at or after the entry. */
    size_t at = LITRYN_SECTIONS_HEADER;
    for (size_t i = 0; i < html->entries; ++i)
    {
        piece_seek(&c, at);
        TRY(segments_taken(m, &c, &at));
        const unsigned char *of = html->directory + i * LITRYN_SECTIONS_ENTRY;
        litryn_section_entry e = {.kind = of[7], .length = (size_t)be64_field(of + 8)};
        if (e.length > html->length + SIZE_MAX / 2 - at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        piece_seek(&c, at);
        while (next < made->length && unit[next].at < at)
        {
            ++next;
        }
        const bool is =
            next < made->length && unit[next].at == at && unit[next].unit->length == e.length;
        TRY(entry_read(m, a, html, &c, is ? &unit[next] : NULL, at, &e));
        TRY(segment_entry(m, &e));
        at += e.length;
        if (at == html->ends[0] || at == html->ends[1] || at == html->ends[2] || e.kind == 4 ||
            i + 1 == html->entries)
        {
            TRY(segment_close(m));
        }
    }
    return LITRYN_OK;
}

/* This sections publication as segments (litryn_section_segment), in order, into `out` (empty, of
 * segment pointers, each held), and into `rest` those of them no list of its pieces says: each
 * entry's bytes are a piece's unit's, a unit made of them (`made`, by offset), else the segment's
 * own. A segment equal to one of the last `rest` (`last`) is that segment. They may be kept beyond
 * the publication, whose allocator is `a`, in `keep`. On failure both may hold some. */
static litryn_result segments_make(litryn_allocator a, litryn_allocator keep,
                                   const litryn_vector *html, const litryn_vector *pieces,
                                   const litryn_vector *made, const litryn_vector *last,
                                   litryn_vector *out, litryn_vector *rest)
{
    sections_read read;
    TRY(sections_of(html, &read));
    size_t slots = 16;
    while (slots < 2 * last->length && slots <= SIZE_MAX / 4 / sizeof(size_t))
    {
        slots *= 2;
    }
    size_t *table = NULL;
    TRY(last->length ? litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table)
                     : LITRYN_OK);
    if (table)
    {
        memset(table, 0, slots * sizeof(size_t));
    }
    litryn_section_segment *const *held = last->data;
    for (size_t i = 0; i < last->length; ++i)
    {
        size_t at = (size_t)held[i]->hash & (slots - 1);
        while (table[at])
        {
            at = (at + 1) & (slots - 1);
        }
        table[at] = i + 1;
    }
    segment_maker m = {
        .keep = keep, .last = last, .table = table, .slots = slots, .out = out, .rest = rest};
    litryn_result r = litryn_vector_init(&m.pending, a, sizeof(litryn_section_entry),
                                         _Alignof(litryn_section_entry));
    r = r == LITRYN_OK ? litryn_vector_init(&m.own, a, 1, 1) : r;
    r = r == LITRYN_OK ? segments_read(&m, a, &read, pieces, made) : r;
    litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
    litryn_vector_destroy(&m.pending);
    litryn_vector_destroy(&m.own);
    return r;
}

/* Whether sections of the writer's header and these segments are exactly `cold`, a whole sections
 * output: its header, every entry's kind and length its directory's, and its bytes the output's. */
static bool segments_cold_equal(const litryn_vector *list, const unsigned char *header,
                                const litryn_vector *cold)
{
    const unsigned char *bytes = cold->data;
    const size_t length = cold->length;
    if (length < LITRYN_SECTIONS_HEADER || memcmp(bytes, header, LITRYN_SECTIONS_HEADER))
    {
        return false;
    }
    const size_t directory_bytes = (size_t)be64_field(bytes + 40);
    if (directory_bytes % LITRYN_SECTIONS_ENTRY ||
        directory_bytes > length - LITRYN_SECTIONS_HEADER)
    {
        return false;
    }
    const size_t content = length - directory_bytes;
    const unsigned char *directory = bytes + content;
    const size_t entries = directory_bytes / LITRYN_SECTIONS_ENTRY;
    litryn_section_segment *const *s = list->data;
    size_t at = LITRYN_SECTIONS_HEADER;
    size_t i = 0;
    for (size_t j = 0; j < list->length; ++j)
    {
        for (size_t k = 0; k < s[j]->count; ++k, ++i)
        {
            const litryn_section_entry *e = &s[j]->entries[k];
            const unsigned char *have = litryn_section_entry_bytes(s[j], k);
            if (i >= entries || directory[i * 16 + 7] != e->kind ||
                be64_field(directory + i * 16 + 8) != e->length || e->length > content - at ||
                (e->length && (!have || memcmp(bytes + at, have, e->length))))
            {
                return false;
            }
            at += e->length;
        }
    }
    return i == entries && at == content;
}

/* The cold oracle: the same output written from nothing, into `out`, which the retained pages'
 * sections must equal exactly; any difference refuses this publication. Its pages are the body's,
 * each painted anew and compared as it was made (litryn_page_body_request.verify), and its packet
 * the writer's whole. */
static litryn_result verify_cold(litryn_native_publication *p, litryn_evaluated_identity identity,
                                 const litryn_native_html_story *stories,
                                 const litryn_native_html_parts *reused,
                                 litryn_packet_writer *writer, size_t cap, litryn_vector *out)
{
    litryn_vector cold = {0};
    litryn_vector packet = {0};
    litryn_vector ends = {0};
    TRY(litryn_packet_writer_whole(writer, &packet, &ends));
    litryn_native_html_parts parts = *reused;
    parts.packet_segments = NULL;
    parts.packet = packet.data;
    parts.packet_ends = ends.data;
    parts.packet_end_count = ends.length;
    parts.runs = NULL;
    parts.pieces = NULL;
    /* Cold: every story's chunks written, none recorded. */
    litryn_native_html_story *fresh = NULL;
    const size_t count = p->children.length;
    litryn_result r = LITRYN_OK;
    if (count)
    {
        r = litryn_allocate(p->allocator, count * sizeof(*fresh),
                            _Alignof(litryn_native_html_story), (void **)&fresh);
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            fresh[i] = stories[i];
            fresh[i].chunk_units = NULL;
            fresh[i].chunk_count = 0;
            fresh[i].chunk_ranges = NULL;
            fresh[i].context_units = NULL;
            fresh[i].context_unit_count = 0;
            fresh[i].context_ranges = NULL;
            fresh[i].written = NULL;
            fresh[i].target_runs = NULL;
            fresh[i].writing = NULL;
            fresh[i].made = NULL;
        }
    }
    parts.source_cuts = NULL;
    parts.source_units = NULL;
    parts.source_chunk_count = 0;
    parts.fresh_source = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_evaluated_publication_html(p->allocator, identity, count ? fresh : stories,
                                              count, p->source->bytes, p->source->length, &parts,
                                              cap, &cold);
    }
    if (fresh)
    {
        litryn_deallocate(p->allocator, fresh, count * sizeof(*fresh),
                          _Alignof(litryn_native_html_story));
    }
    litryn_vector_destroy(&ends);
    litryn_vector_destroy(&packet);
    if (r == LITRYN_OK)
    {
        *out = cold;
        cold = (litryn_vector){0};
    }
    litryn_vector_destroy(&cold);
    return r;
}

/* The selection the edit to `revision` left, as the kept story `c` numbers its source: that of the
 * revision it was composed at, from which its text has only moved. Its text reads as it did then,
 * so the edit was taken back before a page showed it, or was made elsewhere: false where the text
 * holds neither the selection nor what Undo or Redo restored. */
static bool kept_selection(const publication_child *c, litryn_u64 revision,
                           litryn_authored_edit_post_selection *post)
{
    litryn_evaluated_snapshot composed;
    if (litryn_evaluated_get(litryn_render_frame_semantics(c->current->frame), &composed) !=
            LITRYN_OK ||
        composed.identity.source_id.value != post->source_id.value)
    {
        return false;
    }
    if (composed.identity.revision == post->revision)
    {
        return true; /* Kept from an earlier pass of this publication's page settling. */
    }
    const size_t length = c->length;
    const size_t selected[2][2] = {{post->start, post->length},
                                   {post->restored_start, post->restored_length}};
    bool held = false;
    for (size_t k = 0; k < 2; ++k)
    {
        const size_t at = selected[k][0] - c->start;
        held = held || (selected[k][0] > c->start && at < length && selected[k][1] < length - at);
    }
    size_t *const places[] = {&post->start, &post->restored_start, &post->command_start,
                              &post->command_end};
    for (size_t k = 0; k < sizeof(places) / sizeof(*places); ++k)
    {
        *places[k] = (size_t)((litryn_i64)*places[k] - c->shift);
    }
    held = held && post->revision == revision;
    post->revision = composed.identity.revision;
    return held;
}

/* Where the edit left the selection in a presentation (litryn_native_presentation_relocation). */
typedef struct relocation
{
    size_t stop, focus, rank;
    bool relocated, range, initial;
} relocation;

/* The story's. Only a publication of one story, and blank, can choose an initial marker, a kept
 * story one that has not moved; the selection after an edit is instead proved across all. */
static litryn_result relocation_of(const litryn_native_publication *p, const publication_child *c,
                                   const litryn_authored_edit_post_selection *post,
                                   litryn_u64 revision, relocation *out)
{
    const bool alone = p->children.length == 1;
    litryn_authored_edit_post_selection landed = {0};
    bool asked = !c->retained || (alone && !c->shift);
    if (post && post->source_id.value)
    {
        landed = *post;
        asked = !c->retained || kept_selection(c, revision, &landed);
    }
    litryn_native_html_parts at = {0};
    TRY(asked ? litryn_native_presentation_relocation(c->current, post ? &landed : NULL, alone,
                                                      p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY,
                                                      p->request.work, &at)
              : LITRYN_OK);
    *out = (relocation){.stop = at.relocation_stop,
                        .focus = at.relocation_focus,
                        .rank = at.relocation_rank,
                        .relocated = at.relocated,
                        .range = at.relocated_range,
                        .initial = at.relocation_initial};
    return LITRYN_OK;
}

/* All temporary and final materialization shares the producer's live memory cap.
 * Previous HTML survives a failed reserialization. */
litryn_result litryn_native_publication_serialize(litryn_native_publication *p, bool sections,
                                                  const litryn_document_change *change, size_t cap,
                                                  const litryn_authored_edit_post_selection *post,
                                                  size_t typed_page, litryn_native_report *report,
                                                  litryn_serialization_profile *profile)
{
    if (!p || !cap || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 began = litryn_native_cpu_now();
    p->limited = false;
    litryn_native_scene_view scene;
    TRY(litryn_native_scene_get(p->scene, &scene));
    if (profile)
    {
        clock_t (*read_clock)(void) = profile->read_clock;
        *profile = (litryn_serialization_profile){.read_clock = read_clock,
                                                  .invoked = true,
                                                  .revision = scene.identity.revision,
                                                  .publication = scene.identity.frame,
                                                  .source_id = scene.identity.source,
                                                  .source_bytes = p->source->length,
                                                  .sections = sections};
    }
    litryn_inspection_view inspection;
    litryn_inspection_work inspection_work;
    TRY(litryn_native_inspection_get(scene.inspection, &inspection, &inspection_work));
    if ((inspection.pages && !inspection.page_boxes) || !inspection.rows)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector html = {0};
    /* Bytes are retained only for sections, whose directory locates them. */
    litryn_publication_retention *retention = sections ? p->retention : NULL;
    const bool verify = retention && p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    if (retention)
    {
        retention->reused_paint = retention->reused_packet = 0;
    }
    /* No artificial ceiling (DEVELOPMENT "No artificial limits"): output, storage, outlines and
     * drawing work are bounded by memory, the fonts' own outlines and the representation. */
    litryn_text_svg_limits limits = litryn_text_svg_unlimited();
    limits.glyph_runs = p->glyph_runs;
    report->phase = LITRYN_NATIVE_SERIALIZATION;
    /* The packet: sections that are kept refer to its units, which the writer makes where they are
     * read (litryn_native_publication_entry_bytes); any other output holds it whole. */
    litryn_packet_writer *writer = NULL;
    litryn_page_packet *packet = NULL;
    litryn_page_packet_work taken = {0};
    litryn_vector whole = {0};
    litryn_vector whole_ends = {0};
    litryn_stage_count *encoded =
        p->request.work ? &p->request.work->stage[LITRYN_STAGE_SERIALIZATION] : NULL;
    litryn_serialization_begin(profile, 1);
    litryn_result r = litryn_packet_writer_open(p->allocator, scene.inspection, scene.interaction,
                                                SIZE_MAX, encoded, &writer);
    if (r == LITRYN_OK && retention)
    {
        const litryn_page_packet_request request = {.scratch = p->allocator,
                                                    .store = retention->allocator,
                                                    .writer = writer,
                                                    .last = retention->packet,
                                                    .earlier = retention->whole,
                                                    .verify = verify,
                                                    .counted = encoded};
        r = litryn_page_packet_make(&request, &taken, &packet);
        retention->reused_packet = taken.pages;
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_packet_writer_whole(writer, &whole, &whole_ends);
    }
    const size_t packet_length = writer ? litryn_packet_writer_get(writer).length : 0;
    litryn_serialization_end(profile, 1);
    litryn_page_body *body = NULL;
    litryn_page_body_work painted = {0};
    if (r == LITRYN_OK)
    {
        litryn_serialization_begin(profile, 2);
        const litryn_page_body_request request = {.scratch = p->allocator,
                                                  .store = retention ? retention->allocator
                                                                     : p->allocator,
                                                  .scene = p->scene,
                                                  .limits = limits,
                                                  .last = retention ? retention->body : NULL,
                                                  .verify = verify,
                                                  .observe = profile ? svg_stage : NULL,
                                                  .observer = profile};
        r = litryn_page_body_make(&request, &painted, &body);
        litryn_serialization_svg(profile, 4);
        litryn_serialization_end(profile, 2);
    }
    if (retention)
    {
        retention->reused_paint = r == LITRYN_OK ? inspection.pages - painted.painted : 0;
    }
    if (profile)
    {
        profile->pages = inspection.pages;
        profile->painted_pages = painted.painted;
        profile->drawn_lines = painted.drawn_lines;
    }
    size_t pending_pages = 0;
    for (size_t i = 0; scene.pending && i < inspection.pages; ++i)
    {
        pending_pages += scene.pending[i];
    }
    litryn_serialization_begin(profile, 3);
    const litryn_section_list page_list =
        body ? litryn_section_list_of(&body->segments, body->length) : (litryn_section_list){0};
    const litryn_section_list packet_list =
        packet ? litryn_section_list_of(&packet->segments, packet->length)
               : (litryn_section_list){0};
    litryn_native_html_parts parts = {
        .body = &page_list,
        .packet = whole.data,
        .packet_length = packet_length,
        .packet_ends = whole_ends.data,
        .packet_end_count = whole_ends.length,
        .packet_segments = packet ? &packet_list : NULL,
        .flat_snapshot = p->flat_snapshot,
        .pages = inspection.pages,
        .pending_pages = pending_pages,
        .blank_pages = body ? body->blank : 0,
        .page_states = body ? body->states.data : NULL,
        .expected_length = retention ? retention->html_length : 0,
        .sections = sections,
        .resource_namespace = scene.identity.resources,
        .setup = p->setup,
        .counted = p->request.work ? &p->request.work->stage[LITRYN_STAGE_HTML] : NULL};
    parts.publication_work[0] = packet_length;
    parts.publication_work[1] = packet_length;
    parts.paragraph_edits[19] = p->request.faces_kept;    /* The face selection taken. */
    parts.paragraph_edits[20] = p->request.graph_counted; /* No minimum graph built. */
    _Static_assert(LITRYN_NATIVE_STOP_CAUSES == 2, "pendingPages' counts");
    parts.stops[0] = p->request.stop_passes;
    parts.stops[1] = report->stops_refused[LITRYN_NATIVE_STOP_REPEATED_ROWS];
    parts.stops[2] = parts.blank_pages;
    litryn_vector story_list = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&story_list, p->allocator, sizeof(litryn_native_html_story),
                               _Alignof(litryn_native_html_story));
    }
    /* A publication with no story still passes a list (NULL means a single view), so the list
     * holds room for one story at least: from here on its storage exists whenever r is OK. */
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&story_list, p->children.length ? p->children.length : 1);
    }
    if (r == LITRYN_OK)
    {
        story_list.length = p->children.length;
    }
    litryn_native_html_story *stories = story_list.data;
    const publication_child *children = p->children.data;
    size_t matches = 0;
    size_t typed = 0;          /* Of them, those on the page typed on. */
    size_t nearest = SIZE_MAX; /* The best rank of a caret's next stops. */
    /* Where each fresh story's chunks land, to keep them for its next capture. */
    litryn_vector *chunk_ranges = NULL;
    const size_t chunk_children = p->children.length;
    /* And where its context units land: first context, start and end per unit. */
    litryn_vector *contexts_ranges = NULL;
    if (r == LITRYN_OK && sections && chunk_children)
    {
        r = litryn_allocate(p->allocator, chunk_children * sizeof(*chunk_ranges),
                            _Alignof(litryn_vector), (void **)&chunk_ranges);
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            r = litryn_vector_init(&chunk_ranges[i], p->allocator, sizeof(size_t),
                                   _Alignof(size_t));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, chunk_children * sizeof(*contexts_ranges),
                                _Alignof(litryn_vector), (void **)&contexts_ranges);
        }
        if (r == LITRYN_OK)
        {
            memset(contexts_ranges, 0, chunk_children * sizeof(*contexts_ranges));
        }
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            r = litryn_vector_init(&contexts_ranges[i], p->allocator, sizeof(size_t),
                                   _Alignof(size_t));
        }
    }
    /* And what each fresh story's write leaves, with the units it made of its bytes. */
    litryn_snapshot_written **writings = NULL;
    litryn_vector *made_lists = NULL;
    if (r == LITRYN_OK && sections && chunk_children)
    {
        r = litryn_allocate(p->allocator, chunk_children * sizeof(*writings),
                            _Alignof(litryn_snapshot_written *), (void **)&writings);
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            writings[i] = NULL;
        }
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, chunk_children * sizeof(*made_lists),
                                _Alignof(litryn_vector), (void **)&made_lists);
        }
        if (r == LITRYN_OK)
        {
            memset(made_lists, 0, chunk_children * sizeof(*made_lists));
        }
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            r = litryn_vector_init(&made_lists[i], p->allocator, sizeof(litryn_snapshot_made),
                                   _Alignof(litryn_snapshot_made));
        }
    }
    /* Of each story, for the copies that show what one before them does. */
    relocation *relocations = NULL;
    if (r == LITRYN_OK && p->copies)
    {
        r = litryn_allocate(p->allocator, p->children.length * sizeof(*relocations),
                            _Alignof(relocation), (void **)&relocations);
    }
    for (size_t i = 0; r == LITRYN_OK && i < p->children.length; ++i)
    {
        const litryn_native_presentation *child = children[i].current;
        const size_t first = children[i].first;
        if (!child)
        {
            /* A copy of a repeated text not made yet: its page is pending. */
            stories[i] = (litryn_native_html_story){.id = children[i].id};
            continue;
        }
        /* What a story's write leaves is its presentation's: that of the first that shows it. */
        const bool writes = made_lists && !children[i].retained && first == i;
        stories[i] = (litryn_native_html_story){
            .id = children[i].id,
            .view = litryn_render_frame_semantics(child->frame),
            .edits = &child->edits,
            .overset = child->layout.overset,
            .retained = children[i].retained,
            .shift = children[i].shift,
            /* The writer checks each shifted chunk against its mapping bases. */
            .chunk_units = child->chunk_units.data,
            .chunk_count = child->chunk_units.length,
            .chunk_ranges = writes && child->chunk_units.element_size ? &chunk_ranges[i] : NULL,
            .context_units = child->context_units.data,
            .context_firsts = child->context_firsts.data,
            .context_unit_count = child->context_units.length == child->context_firsts.length
                                      ? child->context_units.length
                                      : 0,
            .context_ranges =
                writes && child->context_units.element_size ? &contexts_ranges[i] : NULL,
            .written = child->previous_write ? child->previous_write : child->written,
            .target_runs = child->previous_write ? &child->target_runs : NULL,
            .writing = writes && child->chunk_units.element_size ? &writings[i] : NULL,
            .written_allocator = child->records,
            .made = made_lists ? &made_lists[i] : NULL};
        ++parts.story_reuse[children[i].retained || first != i ? 1 : 0];
        /* A retained story composed nothing for this publication, nor did one that shows what
         * another before it does. */
        if (!children[i].retained && first == i)
        {
            litryn_text_display_view shown;
            if (litryn_text_display_get(litryn_render_frame_display(child->frame), &shown) ==
                LITRYN_OK)
            {
                parts.page_reuse[0] += shown.page_count;
                parts.page_reuse[1] += shown.matched_pages;
                parts.page_reuse[2] += child->reused_records;
                parts.page_reuse[3] += shown.matched_lines;
                parts.page_reuse[4] += child->interaction.lines_passed;
                parts.page_reuse[6] += child->page_semantics.taken_pieces;
                parts.page_reuse[7] += child->layout_continued;
                parts.page_reuse[8] += shown.undecided_pages;
                parts.stops[3] += shown.unbuilt_lines;
                _Static_assert(LITRYN_PARAGRAPH_EDIT_OUTCOMES == 8, "paragraphEdits' counts");
                ++parts.paragraph_edits[child->paragraph_edit];
                if (child->layout.splice < 5)
                {
                    ++parts.paragraph_edits[8 + child->layout.splice];
                }
                _Static_assert(LITRYN_PARAGRAPH_STAGES == 6, "paragraphEdits' stage counts");
                for (size_t k = 0; k < LITRYN_PARAGRAPH_STAGES; ++k)
                {
                    parts.paragraph_edits[13 + k] += (child->taken >> k) & 1u;
                }
                parts.paragraph_edits[21] += child->semantic_paragraphs;
            }
            parts.plan_reuse[0] += child->layout.reuse_hits;
            parts.plan_reuse[1] += child->layout.reuse_misses;
            parts.plan_reuse[2] += child->layout.reuse_key_bytes;
            parts.plan_reuse[3] += child->layout.reuse_compare_bytes;
            parts.plan_reuse[4] += child->layout.reuse_probes;
            parts.plan_reuse[5] += child->layout.reuse_restacked;
            parts.shape_reuse[0] += child->layout.shaping.work.paragraphs;
            parts.shape_reuse[1] += child->layout.shaping.work.signed_paragraphs;
        }
        relocation local = first != i ? relocations[first] : (relocation){0};
        r = first == i ? relocation_of(p, &children[i], post, scene.identity.revision, &local)
                       : LITRYN_OK;
        if (relocations)
        {
            relocations[i] = local;
        }
        if (r == LITRYN_OK && local.relocated)
        {
            size_t anchor;
            size_t focus;
            r = litryn_native_scene_locate_stop(p->scene, scene.identity,
                                                (litryn_native_scene_ref){i, local.stop}, &anchor);
            if (r == LITRYN_OK)
            {
                r = litryn_native_scene_locate_stop(
                    p->scene, scene.identity,
                    (litryn_native_scene_ref){i, local.range ? local.focus : local.stop}, &focus);
            }
            /* The story's own index is released: its fresh endpoints must form one admitted
             * range in the publication's index, which holds the same cells. */
            bool range = true;
            if (r == LITRYN_OK && litryn_native_edit_queries_released(child->interaction.geometry))
            {
                size_t count;
                size_t visits;
                range = litryn_native_edit_range(scene.interaction, scene.identity, anchor, focus,
                                                 (litryn_inspection_scratch){0}, NULL, 0, &count,
                                                 &visits) == LITRYN_OK;
            }
            /* A caret with no stop at its place takes the next of all stories (EDITING "Enter"),
             * and a restored caret its first place with one (EDITING "Undo and Redo"): the best
             * rank, the first story's of equal ones; a stop at the position itself always
             * first. */
            const bool exact = !local.rank;
            /* Repeated text on several pages has the place on each: the page typed on keeps it
             * (EDITING "Headers and footers on the page"). */
            const bool here = typed_page != SIZE_MAX && children[i].page == typed_page;
            bool take = false;
            if (r == LITRYN_OK && range)
            {
                matches += exact;
                typed += exact && here;
                take = (exact && (here || !typed)) || (local.rank < nearest && !matches);
                nearest = !exact && local.rank < nearest ? local.rank : nearest;
            }
            litryn_native_edit_stop stop;
            if (take)
            {
                r = litryn_native_edit_stop_get(scene.interaction, scene.identity, anchor, &stop);
            }
            if (r == LITRYN_OK && take)
            {
                parts.relocation_initial = local.initial;
                parts.relocation_target = stop.target;
                parts.relocation_stop = anchor;
                parts.relocation_focus = focus;
                parts.relocated_range = local.range;
            }
        }
    }
    litryn_deallocate(p->allocator, relocations,
                      relocations ? p->children.length * sizeof(*relocations) : 0,
                      _Alignof(relocation));
    parts.relocated = matches == 1 || typed == 1 || (!matches && nearest != SIZE_MAX);
    parts.relocation_reveal =
        post && (post->kind == LITRYN_AUTHORED_EDIT_POST_RESTORED || post->selected);
    const litryn_evaluated_identity identity = {scene.identity.frame,
                                                scene.identity.evaluation,
                                                scene.identity.revision,
                                                {scene.identity.source},
                                                p->source->length};
    litryn_serialization_end(profile, 3);
    /* Retained units are referred to, not copied into the output. */
    litryn_vector pieces = {0};
    /* A complete output refers to the pages and the packet, which it then holds, and is written in
     * buffers that are handed on as they fill: none of it is copied into one buffer. */
    litryn_vector held = {0};
    const bool by_reference = !sections && !p->one_buffer;
    if (r == LITRYN_OK && (retention || by_reference))
    {
        r = litryn_vector_init(&pieces, p->allocator, sizeof(litryn_section_piece),
                               _Alignof(litryn_section_piece));
        parts.pieces = &pieces;
    }
    if (r == LITRYN_OK && by_reference)
    {
        r = litryn_vector_init(&held, p->allocator, sizeof(litryn_vector), _Alignof(litryn_vector));
        parts.held = &held;
    }
    /* The source's chunks, each the retained one's unit where the edit left it alone. */
    litryn_vector cut_list = {0};
    litryn_vector source_list = {0};
    litryn_vector fresh_source = {0};
    litryn_vector made = {0};
    const size_t *source_cuts = NULL;
    litryn_section_unit *const *source_units = NULL;
    size_t source_count = 0;
    if (r == LITRYN_OK && retention && !p->flat_snapshot)
    {
        r = litryn_vector_init(&cut_list, p->allocator, sizeof(size_t), _Alignof(size_t));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&source_list, p->allocator, sizeof(litryn_section_unit *),
                                   _Alignof(litryn_section_unit *));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_snapshot_source_cuts(&retention->source, change,
                                            p->request.document.revision, p->source->bytes,
                                            p->source->length, &cut_list, &source_list);
        }
        if (r == LITRYN_OK)
        {
            source_cuts = cut_list.data;
            source_units = source_list.data;
            source_count = source_list.length;
        }
        /* Verify cuts the whole source as a cold write does. */
        for (size_t k = 0; r == LITRYN_OK && verify && k < source_count; ++k)
        {
            if (litryn_source_chunk_end(p->source->bytes, p->source->length, source_cuts[k]) !=
                source_cuts[k + 1])
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&fresh_source, p->allocator, sizeof(size_t), _Alignof(size_t));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&made, p->allocator, sizeof(made_unit), _Alignof(made_unit));
        }
        parts.source_cuts = source_cuts;
        parts.source_units = source_units;
        parts.source_chunk_count = source_count;
        parts.fresh_source = &fresh_source;
    }
    /* Runs of known snapshot units the writer takes as the last sections' segments. */
    litryn_section_runs runs = {0};
    size_t *runs_table = NULL;
    if (r == LITRYN_OK && retention && retention->segments.length)
    {
        r = runs_make(p->allocator, &retention->segments, &runs, &runs_table);
        parts.runs = runs_table ? &runs : NULL;
    }
    if (r == LITRYN_OK)
    {
        litryn_serialization_begin(profile, 4);
        r = litryn_evaluated_publication_html(p->allocator, identity, stories, p->children.length,
                                              p->source->bytes, p->source->length, &parts, cap,
                                              &html);
        litryn_serialization_end(profile, 4);
    }
    if (r == LITRYN_OK && source_cuts)
    {
        if (profile)
        {
            profile->source_chunks = source_count;
            profile->encoded_chunks = fresh_source.length / 3;
        }
        litryn_snapshot_source_keep(retention->allocator, &retention->source,
                                    p->request.document.revision, source_cuts, source_units,
                                    source_count, &fresh_source, &html, &made);
    }
    /* A fresh story keeps the chunks just written, whole, for its next capture: a chunk it
     * referred to keeps its unit, and each other is made a unit of its bytes in the buffer. A
     * range wholly in the buffer stands at its logical offset less the pieces before it. */
    const litryn_section_piece *placed = pieces.data;
    for (size_t i = 0; r == LITRYN_OK && chunk_ranges && i < chunk_children; ++i)
    {
        if (!stories[i].chunk_ranges)
        {
            continue;
        }
        litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
        const size_t *range = chunk_ranges[i].data;
        const size_t count = chunk_ranges[i].length / 2;
        litryn_section_unit **chunk = child->chunk_units.data;
        if (!count || chunk_ranges[i].length % 2 ||
            (child->chunk_units.length && child->chunk_units.length != count))
        {
            for (size_t k = 0; k < child->chunk_units.length; ++k)
            {
                litryn_section_unit_drop(chunk[k]);
            }
            child->chunk_units.length = 0;
            continue;
        }
        if (!child->chunk_units.length)
        {
            r = litryn_vector_reserve_exact(&child->chunk_units, count);
            chunk = child->chunk_units.data;
            for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
            {
                chunk[k] = NULL;
            }
            child->chunk_units.length = r == LITRYN_OK ? count : 0;
        }
        size_t piece = 0;
        size_t outside = 0;
        const size_t made_before = made.length;
        for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
        {
            if (chunk[k])
            {
                continue;
            }
            while (piece < pieces.length && placed[piece].at < range[2 * k + 1])
            {
                outside += placed[piece++].length;
            }
            r = range[2 * k] <= range[2 * k + 1] && range[2 * k] >= outside &&
                        range[2 * k + 1] - outside <= html.length
                    ? litryn_section_unit_create(
                          child->records, (const unsigned char *)html.data + range[2 * k] - outside,
                          range[2 * k + 1] - range[2 * k], &chunk[k])
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            const made_unit entry = {range[2 * k], chunk[k]};
            if (r == LITRYN_OK && made.element_size)
            {
                r = litryn_vector_append(&made, &entry, 1);
            }
        }
        if (r != LITRYN_OK)
        {
            made.length = made_before;
            /* A partial store would claim nothing it lacks, but keep it simple: none. */
            for (size_t k = 0; k < child->chunk_units.length; ++k)
            {
                litryn_section_unit_drop(chunk[k]);
            }
            child->chunk_units.length = 0;
            r = LITRYN_OK;
        }
    }
    /* And its context units as written, which its next capture keeps where they write the same:
     * one it referred to keeps its unit, and each other is made a unit of its bytes. */
    for (size_t i = 0; r == LITRYN_OK && contexts_ranges && i < chunk_children; ++i)
    {
        litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
        if (!stories[i].context_ranges)
        {
            continue;
        }
        const size_t *range = contexts_ranges[i].data;
        const size_t count = contexts_ranges[i].length / 3;
        litryn_section_unit **unit = child->context_units.data;
        /* Units kept at capture stand for these very firsts; any others are dropped. */
        bool kept = child->context_units.length == count && child->context_firsts.length == count;
        for (size_t k = 0; kept && k < count; ++k)
        {
            kept = ((const size_t *)child->context_firsts.data)[k] == range[3 * k];
        }
        if (!kept)
        {
            for (size_t k = 0; k < child->context_units.length; ++k)
            {
                litryn_section_unit_drop(unit[k]);
            }
            child->context_units.length = 0;
            child->context_firsts.length = 0;
            r = litryn_vector_reserve_exact(&child->context_units, count);
            r = r == LITRYN_OK ? litryn_vector_reserve_exact(&child->context_firsts, count) : r;
            unit = child->context_units.data;
            for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
            {
                unit[k] = NULL;
                ((size_t *)child->context_firsts.data)[k] = range[3 * k];
            }
            child->context_units.length = r == LITRYN_OK ? count : 0;
            child->context_firsts.length = r == LITRYN_OK ? count : 0;
        }
        size_t piece = 0;
        size_t outside = 0;
        const size_t made_before = made.length;
        for (size_t k = 0; r == LITRYN_OK && k < child->context_units.length; ++k)
        {
            if (unit[k])
            {
                continue;
            }
            while (piece < pieces.length && placed[piece].at < range[3 * k + 2])
            {
                outside += placed[piece++].length;
            }
            r = range[3 * k + 1] <= range[3 * k + 2] && range[3 * k + 1] >= outside &&
                        range[3 * k + 2] - outside <= html.length
                    ? litryn_section_unit_create(child->records,
                                                 (const unsigned char *)html.data +
                                                     range[3 * k + 1] - outside,
                                                 range[3 * k + 2] - range[3 * k + 1], &unit[k])
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            const made_unit entry = {range[3 * k + 1], unit[k]};
            if (r == LITRYN_OK && made.element_size)
            {
                r = litryn_vector_append(&made, &entry, 1);
            }
        }
        if (r != LITRYN_OK)
        {
            made.length = made_before;
            for (size_t k = 0; k < child->context_units.length; ++k)
            {
                litryn_section_unit_drop(unit[k]);
            }
            child->context_units.length = 0;
            child->context_firsts.length = 0;
            r = LITRYN_OK;
        }
    }
    /* What each fresh story's write left, for its next capture to carry, and the units it made,
     * listed for snapshot_reuse. */
    for (size_t i = 0; r == LITRYN_OK && writings && i < chunk_children; ++i)
    {
        if (!stories[i].writing)
        {
            continue;
        }
        litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
        litryn_snapshot_written_drop(child->previous_write);
        child->previous_write = NULL;
        litryn_vector_destroy(&child->target_runs);
        litryn_snapshot_written_drop(child->written);
        child->written = writings[i];
        writings[i] = NULL;
        if (child->written && made.element_size &&
            litryn_vector_append(&made, made_lists[i].data, made_lists[i].length) != LITRYN_OK)
        {
            /* Not listed, they are copied as any other unit written: none is held twice. */
            litryn_snapshot_written_drop(child->written);
            child->written = NULL;
        }
    }
    /* Made units by output offset, as snapshot_reuse reads them: each story's chunks were
     * appended before every story's contexts. */
    if (made.length > 1)
    {
        qsort(made.data, made.length, sizeof(made_unit), made_order);
    }
    /* The complete output's packet, which its pieces refer to as they do to its pages. */
    if (r == LITRYN_OK && by_reference)
    {
        r = litryn_vector_append(&held, &whole, 1);
        if (r == LITRYN_OK)
        {
            whole = (litryn_vector){0};
        }
    }
    /* The cold oracle's output, which the sections' segments must make exactly. */
    litryn_vector cold = {0};
    if (r == LITRYN_OK && verify)
    {
        r = verify_cold(p, identity, stories, &parts, writer, cap, &cold);
    }
    /* Sections as segments: what is of neither the pages nor the packet, `rest`, each stretch equal
     * to one of the last publication's that very segment. Without a retention none is kept beyond
     * this output. */
    litryn_vector segments = {0};
    litryn_vector rest = {0};
    const litryn_vector no_segments = {0};
    if (r == LITRYN_OK && sections)
    {
        const litryn_allocator keep = retention ? retention->allocator : p->allocator;
        r = litryn_vector_init(&segments, p->allocator, sizeof(litryn_section_segment *),
                               _Alignof(litryn_section_segment *));
        r = r == LITRYN_OK ? litryn_vector_init(&rest, keep, sizeof(litryn_section_segment *),
                                                _Alignof(litryn_section_segment *))
                           : r;
        r = r == LITRYN_OK
                ? segments_make(p->allocator, keep, &html, &pieces, &made,
                                retention ? &retention->segments : &no_segments, &segments, &rest)
                : r;
    }
    /* The whole sections: the header with the directory the segments' entries make, those of a
     * list or a run among them, which the writer did not write. */
    size_t sections_length = 0;
    if (r == LITRYN_OK && sections)
    {
        size_t entries = 0;
        sections_length = LITRYN_SECTIONS_HEADER;
        litryn_section_segment *const *list = segments.data;
        for (size_t j = 0; j < segments.length; ++j)
        {
            entries += list[j]->count;
            sections_length += list[j]->length;
        }
        sections_length += entries * LITRYN_SECTIONS_ENTRY;
        litryn_u64 value = (litryn_u64)entries * LITRYN_SECTIONS_ENTRY;
        for (size_t b = 48; b > 40; --b, value >>= 8)
        {
            ((unsigned char *)html.data)[b - 1] = (unsigned char)(value & 255u);
        }
    }
    /* Under verify the sections the segments make are the cold output exactly. */
    if (r == LITRYN_OK && cold.element_size && !segments_cold_equal(&segments, html.data, &cold))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_destroy(&cold);
    litryn_vector_destroy(&made);
    litryn_vector_destroy(&fresh_source);
    litryn_vector_destroy(&source_list);
    litryn_vector_destroy(&cut_list);
    if (r == LITRYN_OK && retention)
    {
        retention->html_length = html.length;
        retention_pages(retention, body, packet, pending_pages != 0);
        /* What the next one's segments are compared with. */
        segments_drop(&retention->segments);
        litryn_vector_destroy(&retention->segments);
        retention->segments = rest;
        rest = (litryn_vector){0};
    }
    report->packet_bytes = packet_length;
    report->svg_bytes = page_list.length;
    report->kept_units = taken.units;
    report->regions = inspection.region_count;
    report->query_bytes = scene.storage_bytes;
    litryn_serialization_begin(profile, 5);
    litryn_vector_destroy(&story_list);
    litryn_vector_destroy(&whole_ends);
    litryn_vector_destroy(&whole);
    if (runs_table)
    {
        litryn_deallocate(p->allocator, runs_table, runs.slots * sizeof(size_t), _Alignof(size_t));
    }
    for (size_t i = 0; chunk_ranges && i < chunk_children; ++i)
    {
        litryn_vector_destroy(&chunk_ranges[i]);
    }
    if (chunk_ranges)
    {
        litryn_deallocate(p->allocator, chunk_ranges, chunk_children * sizeof(*chunk_ranges),
                          _Alignof(litryn_vector));
    }
    for (size_t i = 0; contexts_ranges && i < chunk_children; ++i)
    {
        litryn_vector_destroy(&contexts_ranges[i]);
    }
    if (contexts_ranges)
    {
        litryn_deallocate(p->allocator, contexts_ranges, chunk_children * sizeof(*contexts_ranges),
                          _Alignof(litryn_vector));
    }
    for (size_t i = 0; made_lists && i < chunk_children; ++i)
    {
        litryn_snapshot_written_drop(writings[i]);
        litryn_vector_destroy(&made_lists[i]);
    }
    if (made_lists)
    {
        litryn_deallocate(p->allocator, made_lists, chunk_children * sizeof(*made_lists),
                          _Alignof(litryn_vector));
    }
    if (writings)
    {
        litryn_deallocate(p->allocator, writings, chunk_children * sizeof(*writings),
                          _Alignof(litryn_snapshot_written *));
    }
    /* What the output wrote: its buffer and the buffers it holds, but not retained units. */
    size_t written = html.length;
    for (size_t k = 0; !sections && k < pieces.length; ++k)
    {
        written += ((const litryn_section_piece *)pieces.data)[k].length;
    }
    if (r == LITRYN_OK)
    {
        litryn_native_publication_release_html(p);
        if (sections)
        {
            /* The segments stand for every byte after the header and hold every unit they
             * refer to: the buffer and its pieces go. */
            memcpy(p->sections_header, html.data, LITRYN_SECTIONS_HEADER);
            p->sections_length = sections_length;
            p->segments = segments;
            segments = (litryn_vector){0};
            /* What makes the packet units' bytes. */
            p->packet = packet;
            p->writer = packet ? writer : NULL;
            writer = packet ? NULL : writer;
            packet = NULL;
        }
        else
        {
            p->html = html;
            p->pieces = pieces;
            p->held = held;
            html = pieces = held = (litryn_vector){0};
            p->body = by_reference ? body : NULL;
            body = by_reference ? NULL : body;
        }
        report->phase = LITRYN_NATIVE_READY;
    }
    litryn_vector_destroy(&html);
    litryn_page_body_drop(body);
    litryn_page_packet_drop(packet);
    litryn_packet_writer_close(writer);
    pieces_release(&pieces, &held);
    segments_drop(&segments);
    litryn_vector_destroy(&segments);
    segments_drop(&rest);
    litryn_vector_destroy(&rest);
    litryn_serialization_end(profile, 5);
    if (profile)
    {
        profile->result = r;
        profile->packet_bytes = report->packet_bytes;
        profile->svg_bytes = report->svg_bytes;
        profile->output_bytes = r == LITRYN_OK ? written : 0;
    }
    const litryn_u64 elapsed = litryn_native_cpu_elapsed(began, litryn_native_cpu_now());
    if (elapsed <= UINT64_MAX - report->cpu_us[9])
    {
        report->cpu_us[9] += elapsed;
    }
    return r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited ? LITRYN_ERROR_LIMIT : r;
}

litryn_result litryn_native_publication_sections(const litryn_native_publication *p,
                                                 const unsigned char **header,
                                                 litryn_section_segment *const **segments,
                                                 size_t *count, size_t *length)
{
    if (!p || !header || !segments || !count || !length || !p->segments.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *header = p->sections_header;
    *segments = p->segments.data;
    *count = p->segments.length;
    *length = p->sections_length;
    return LITRYN_OK;
}

void litryn_native_publication_release_html(litryn_native_publication *p)
{
    if (p)
    {
        litryn_vector_destroy(&p->html);
        pieces_release(&p->pieces, &p->held);
        litryn_page_body_drop(p->body);
        p->body = NULL;
        litryn_page_packet_drop(p->packet);
        p->packet = NULL;
        litryn_packet_writer_close(p->writer);
        p->writer = NULL;
        p->packet_page = 0;
        segments_drop(&p->segments);
        litryn_vector_destroy(&p->segments);
        memset(p->sections_header, 0, sizeof(p->sections_header));
        p->sections_length = 0;
    }
}

litryn_result litryn_native_publication_entry_bytes(litryn_native_publication *p,
                                                    const litryn_section_segment *segment,
                                                    size_t entry, const unsigned char **bytes)
{
    if (!p || !segment || !bytes || entry >= segment->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *bytes = litryn_section_entry_bytes(segment, entry);
    const size_t length = segment->entries[entry].length;
    if (*bytes || !length)
    {
        return LITRYN_OK;
    }
    /* A reader in order asks for the last one's page again, or the next. */
    const size_t page =
        p->packet ? litryn_page_packet_page(p->packet, segment, p->packet_page) : SIZE_MAX;
    if (page == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    p->packet_page = page;
    size_t made;
    TRY(litryn_packet_writer_unit(p->writer, page, entry, bytes, &made));
    return made == length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_native_publication_pieces(const litryn_native_publication *p,
                                               const litryn_section_piece **pieces, size_t *count,
                                               size_t *length)
{
    if (!p || !pieces || !count || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *pieces = p->pieces.data;
    *count = p->pieces.length;
    size_t total = p->html.length;
    for (size_t i = 0; i < p->pieces.length; ++i)
    {
        total += ((const litryn_section_piece *)p->pieces.data)[i].length;
    }
    *length = total;
    return LITRYN_OK;
}

litryn_result litryn_native_publication_html(const litryn_native_publication *p,
                                             const unsigned char **bytes, size_t *length)
{
    if (!p || !bytes || !length || !p->html.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *bytes = p->html.data;
    *length = p->html.length;
    return LITRYN_OK;
}
