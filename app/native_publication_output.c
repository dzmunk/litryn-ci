/* The publication's output: the retention kept between publications, the reuse of the last
 * output's source, snapshot, units and paint, the serialization and its cold check. */
#include "native_inspection_packet.h"
#include "native_publication_internal.h"
#include "native_timing.h"
#include "snapshot_units.h"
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
        r = litryn_vector_push(lists[k], &s, sizeof(litryn_section_segment *));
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
    m->hash = 0;
    return r;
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

/* The lists of segments standing at `*at`, taken as they are, and `*at` after them: they have no
 * directory entries. */
static litryn_result segments_taken(segment_maker *m, piece_cursor *c, size_t *at)
{
    for (; c->k < c->count && c->piece[c->k].at == *at &&
           c->piece[c->k].kind == LITRYN_SECTION_LIST_PIECE;
         ++c->k)
    {
        const litryn_section_piece *piece = &c->piece[c->k];
        const litryn_section_list *list = piece->list;
        TRY(segment_close(m));
        TRY(litryn_vector_append(m->out, list->segments, list->count));
        for (size_t k = 0; k < list->count; ++k)
        {
            litryn_section_segment_hold(list->segments[k]);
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

/* A directory entry between lists. The lists have already been taken,
 * so the bytes here are in the output buffer at the logical offset less
 * the lengths of preceding lists. */
static litryn_result entry_read(segment_maker *m, const sections_read *html, const piece_cursor *c,
                                size_t at, litryn_section_entry *e)
{
    const litryn_section_piece *piece = c->k < c->count ? &c->piece[c->k] : NULL;
    if ((piece && piece->at < at + e->length) || at < c->outside ||
        at - c->outside > html->length || e->length > html->length - (at - c->outside))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    e->offset = m->own.length;
    TRY(litryn_vector_append(&m->own, html->bytes + (at - c->outside), e->length));
    m->hash = litryn_section_entry_hash(m->hash, e, m->own.data);
    return litryn_vector_push(&m->pending, e, sizeof(*e));
}

static litryn_result segments_read(segment_maker *m, const sections_read *html,
                                   const litryn_vector *pieces)
{
    piece_cursor c = {pieces->data, pieces->length, 0, 0};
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
        TRY(entry_read(m, html, &c, at, &e));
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
 * such segment owns its bytes. A segment equal to one of the last `rest` (`last`) is that segment.
 * They may be kept beyond the publication, whose allocator is `a`, in `keep`. On failure both may
 * hold some. */
static litryn_result segments_make(litryn_allocator a, litryn_allocator keep,
                                   const litryn_vector *html, const litryn_vector *pieces,
                                   const litryn_vector *last, litryn_vector *out,
                                   litryn_vector *rest)
{
    sections_read read;
    TRY(sections_of(html, &read));
    size_t slots = 16;
    while (slots < 2 * last->length && slots <= SIZE_MAX / 4 / sizeof(size_t))
    {
        slots *= 2;
    }
    size_t *table = NULL;
    if (last->length)
    {
        TRY(litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table));
        memset(table, 0, slots * sizeof(size_t));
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
    }
    segment_maker m = {
        .keep = keep, .last = last, .table = table, .slots = slots, .out = out, .rest = rest};
    litryn_result r = litryn_vector_init(&m.pending, a, sizeof(litryn_section_entry),
                                         _Alignof(litryn_section_entry));
    r = r == LITRYN_OK ? litryn_vector_init(&m.own, a, 1, 1) : r;
    r = r == LITRYN_OK ? segments_read(&m, &read, pieces) : r;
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
    parts.pieces = NULL;
    /* No pieces. Emit every row from its capture independently of any
     * previous write or how its records are grouped in storage. This
     * independent pass counts the rows it writes too. */
    litryn_result r =
        litryn_evaluated_publication_html(p->allocator, identity, stories, p->children.length,
                                          p->source->bytes, p->source->length, &parts, cap, &cold);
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
 * holds neither the selection nor any of what Undo or Redo restored. */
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
    const size_t start = c->declaration.start;
    const size_t length = c->declaration.length;
    bool held = post->start > start && post->start - start < length &&
                post->length < length - (post->start - start);
    held = held || (post->restored_start < start + length &&
                    post->restored_start + post->restored_length > start);
    size_t *const places[] = {&post->start, &post->restored_start, &post->command_start,
                              &post->command_end};
    for (size_t k = 0; k < sizeof(places) / sizeof(*places); ++k)
    {
        *places[k] = (size_t)((litryn_i64)*places[k] - c->moved.by);
    }
    held = held && post->revision == revision;
    post->revision = composed.identity.revision;
    return held;
}

/* Where the edit left the selection in a presentation (litryn_native_presentation_relocation). */
typedef struct relocation
{
    size_t stop, focus, rank, place;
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
    bool asked = !c->retained || (alone && !c->moved.by);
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
    *out =
        (relocation){.stop = at.relocation_stop,
                     .focus = at.relocation_focus,
                     .rank = at.relocation_rank,
                     .place = at.relocation_place ? at.relocation_place + (size_t)c->moved.by : 0,
                     .relocated = at.relocated,
                     .range = at.relocated_range,
                     .initial = at.relocation_initial};
    return LITRYN_OK;
}

/* A story's text as a snapshot tells it: a copy of a repeated text not made yet has none, and its
 * page is pending. */
static litryn_native_html_story story_text(const publication_child *c)
{
    const litryn_native_presentation *n = c->current;
    return n ? (litryn_native_html_story){.id = c->id,
                                          .view = litryn_render_frame_semantics(n->frame),
                                          .edits = &n->edits,
                                          .overset = n->layout.overset,
                                          .retained = c->retained,
                                          .shift = c->moved.by}
             : (litryn_native_html_story){.id = c->id};
}

static litryn_evaluated_identity output_identity(const litryn_native_publication *p,
                                                 const litryn_native_scene_view *scene)
{
    return (litryn_evaluated_identity){scene->identity.frame,
                                       scene->identity.evaluation,
                                       scene->identity.revision,
                                       {scene->identity.source},
                                       p->source->length};
}

litryn_result litryn_native_publication_inspection(const litryn_native_publication *p,
                                                   litryn_allocator a, size_t cap,
                                                   litryn_vector *out)
{
    if (!p || !p->source || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_scene_view scene;
    TRY(litryn_native_scene_get(p->scene, &scene));
    const size_t count = p->children.length;
    litryn_vector stories = {0};
    litryn_result r = litryn_vector_init(&stories, a, sizeof(litryn_native_html_story),
                                         _Alignof(litryn_native_html_story));
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&stories, count) : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_native_html_story story =
            story_text((const publication_child *)p->children.data + i);
        r = litryn_vector_append(&stories, &story, 1);
    }
    r = r == LITRYN_OK ? litryn_evaluated_inspection(a, output_identity(p, &scene), stories.data,
                                                     count, p->source->bytes, cap, out)
                       : r;
    litryn_vector_destroy(&stories);
    return r;
}

/* All temporary and final materialization shares the producer's live memory cap.
 * Previous HTML survives a failed reserialization. */
litryn_result litryn_native_publication_serialize(litryn_native_publication *p, bool sections,
                                                  size_t cap,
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
    size_t nearest = SIZE_MAX; /* The best rank of a caret's next stops, and its place. */
    size_t nearest_place = 0;
    const size_t story_count = p->children.length;
    /* A retained write per capture, shared by copies of its text. */
    litryn_snapshot_written **writings = NULL;
    if (r == LITRYN_OK && retention && story_count)
    {
        r = litryn_allocate(p->allocator, story_count * sizeof(*writings),
                            _Alignof(litryn_snapshot_written *), (void **)&writings);
        for (size_t i = 0; r == LITRYN_OK && i < story_count; ++i)
        {
            writings[i] = NULL;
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
        const size_t first = relocations ? children[i].first : i;
        stories[i] = story_text(&children[i]);
        if (!child)
        {
            continue;
        }
        stories[i].written = child->previous_write ? child->previous_write : child->written;
        stories[i].target_changes = child->previous_write ? &child->target_changes : NULL;
        /* What a story's write leaves is its presentation's: that of the first that shows it. */
        if (writings && !children[i].retained && !child->written)
        {
            if (first > i || children[first].current != child)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            stories[i].writing = &writings[first];
            /* Sent sections can outlive the publication and its capture. */
            stories[i].written_allocator = retention->allocator;
        }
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
                parts.page_reuse[2] += child->moved_pages;
                parts.page_reuse[3] += shown.matched_lines;
                parts.page_reuse[4] += child->interaction.lines_passed;
                parts.page_reuse[6] += child->moved_lines;
                parts.page_reuse[7] += child->layout_continued;
                parts.page_reuse[8] += shown.unbuilt_pages;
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
                size_t visits;
                range = litryn_native_edit_range_stands(scene.interaction, scene.identity, anchor,
                                                        focus, &visits) == LITRYN_OK;
            }
            /* A caret with no stop at its place takes the next of all stories (EDITING "Enter"),
             * and a restored caret its first place with one (EDITING "Undo and Redo"): the best
             * rank, of equal ones the later place, of one place the first story's; a stop at the
             * position itself always first. */
            const bool exact = !local.rank;
            /* Repeated text on several pages has the place on each: the page typed on keeps it
             * (EDITING "Headers and footers on the page"). */
            const bool here = typed_page != SIZE_MAX && children[i].page == typed_page;
            bool take = false;
            if (r == LITRYN_OK && range)
            {
                matches += exact;
                typed += exact && here;
                const bool better =
                    local.rank < nearest || (local.rank == nearest && local.place > nearest_place);
                take = (exact && (here || !typed)) || (better && !matches);
                nearest_place = !exact && better ? local.place : nearest_place;
                nearest = !exact && better ? local.rank : nearest;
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
    const litryn_evaluated_identity identity = output_identity(p, &scene);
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
    if (r == LITRYN_OK)
    {
        litryn_serialization_begin(profile, 4);
        r = litryn_evaluated_publication_html(p->allocator, identity, stories, p->children.length,
                                              p->source->bytes, p->source->length, &parts, cap,
                                              &html);
        litryn_serialization_end(profile, 4);
    }
    /* The cold oracle's output, which the sections' segments must make exactly. */
    litryn_vector cold = {0};
    if (r == LITRYN_OK && verify)
    {
        r = verify_cold(p, identity, stories, &parts, writer, cap, &cold);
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
                ? segments_make(p->allocator, keep, &html, &pieces,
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
    litryn_vector_destroy(&whole_ends);
    litryn_vector_destroy(&whole);
    /* Publish a capture's write only after assembling and checking every
     * section. The lists retained by this output already hold the segments. */
    for (size_t i = 0; writings && i < story_count; ++i)
    {
        if (r == LITRYN_OK && stories[i].writing == &writings[i])
        {
            litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
            litryn_snapshot_written_drop(child->previous_write);
            child->previous_write = NULL;
            litryn_vector_destroy(&child->target_changes);
            litryn_snapshot_written_drop(child->written);
            child->written = writings[i];
        }
        else
        {
            litryn_snapshot_written_drop(writings[i]);
        }
    }
    if (writings)
    {
        litryn_deallocate(p->allocator, writings, story_count * sizeof(*writings),
                          _Alignof(litryn_snapshot_written *));
    }
    litryn_vector_destroy(&story_list);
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
