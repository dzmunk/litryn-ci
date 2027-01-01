#ifndef LITRYN_TEST_OUTPUT_WHOLE_H
#define LITRYN_TEST_OUTPUT_WHOLE_H
/* A publication's whole output as a reader receives it, joined here by the test's own code: a
 * complete output's buffer, with each piece held outside it at its logical offset, a base64 piece
 * encoded by the encoder below rather than the worker's; sections from their header and
 * segments. A NUL follows the bytes (not counted), so a reader may
 * scan them as a string up to the first byte the output holds. */
#include "live_session.h"
#include "native_publication.h"
#include "test.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline bool whole_base64(litryn_vector *out, const unsigned char *bytes, size_t length)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < length; i += 3)
    {
        unsigned char group[3] = {0, 0, 0};
        const size_t n = length - i < 3 ? length - i : 3;
        memcpy(group, bytes + i, n);
        const char text[4] = {alphabet[group[0] >> 2],
                              alphabet[(group[0] & 3) << 4 | group[1] >> 4],
                              n > 1 ? alphabet[(group[1] & 15) << 2 | group[2] >> 6] : '=',
                              n > 2 ? alphabet[group[2] & 63] : '='};
        CHECK(litryn_vector_append(out, text, 4) == LITRYN_OK);
    }
    return true;
}

/* buffer's bytes with count pieces between them; piece k is at[k], length[k], bytes[k], base64[k]
 * read through a stride, so either piece type serves. */
static inline bool whole_join(const unsigned char *buffer, size_t buffer_length, const void *pieces,
                              size_t count, size_t stride, size_t at_offset, size_t length_offset,
                              size_t bytes_offset, size_t base64_offset, litryn_vector *out)
{
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    size_t logical = 0;
    size_t taken = 0;
    for (size_t k = 0; k <= count; ++k)
    {
        const unsigned char *piece = (const unsigned char *)pieces + k * stride;
        size_t at = SIZE_MAX;
        if (k < count)
        {
            memcpy(&at, piece + at_offset, sizeof(at));
        }
        const size_t before = k < count ? at - logical : buffer_length - taken;
        CHECK(k == count || at >= logical);
        CHECK(before <= buffer_length - taken);
        CHECK(litryn_vector_append(out, buffer + taken, before) == LITRYN_OK);
        taken += before;
        logical += before;
        if (k < count)
        {
            size_t length;
            size_t base64;
            const unsigned char *bytes;
            memcpy(&length, piece + length_offset, sizeof(length));
            memcpy(&base64, piece + base64_offset, sizeof(base64));
            memcpy(&bytes, piece + bytes_offset, sizeof(bytes));
            CHECK(bytes || !length);
            const size_t was = out->length;
            CHECK(base64 ? whole_base64(out, bytes, base64)
                         : litryn_vector_append(out, bytes, length) == LITRYN_OK);
            CHECK(out->length - was == length);
            logical += length;
        }
    }
    CHECK(taken == buffer_length);
    CHECK(litryn_vector_append(out, "", 1) == LITRYN_OK);
    --out->length;
    return true;
}

/* Gives the bytes of a segment's entry whose unit has none, until the next one is asked for. */
typedef litryn_result (*sections_read)(void *user, const litryn_section_segment *segment,
                                       size_t entry, const unsigned char **bytes);

/* Sections whole: their header, each segment entry's bytes in order, those a unit does not hold
 * read as a writer reaches them, and the directory, each entry's kind in byte 7 and its big-endian
 * length in bytes 8 to 15, written here. */
static inline bool sections_join(const unsigned char *header,
                                 litryn_section_segment *const *segments, size_t count,
                                 size_t length, sections_read read, void *user, litryn_vector *out)
{
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_append(out, header, 48) == LITRYN_OK);
    size_t entries = 0;
    for (size_t j = 0; j < count; ++j)
    {
        const litryn_section_segment *s = segments[j];
        for (size_t k = 0; k < s->count; ++k, ++entries)
        {
            const litryn_section_entry *e = &s->entries[k];
            const unsigned char *bytes = litryn_section_entry_bytes(s, k);
            CHECK(bytes || !e->length || read(user, s, k, &bytes) == LITRYN_OK);
            CHECK(bytes || !e->length);
            CHECK(litryn_vector_append(out, bytes, e->length) == LITRYN_OK);
        }
    }
    for (size_t j = 0; j < count; ++j)
    {
        for (size_t k = 0; k < segments[j]->count; ++k)
        {
            unsigned char entry[16] = {0};
            entry[7] = (unsigned char)segments[j]->entries[k].kind;
            size_t value = segments[j]->entries[k].length;
            for (size_t b = 16; b > 8; --b, value >>= 8)
            {
                entry[b - 1] = (unsigned char)(value & 255u);
            }
            CHECK(litryn_vector_append(out, entry, sizeof(entry)) == LITRYN_OK);
        }
    }
    size_t directory = 0;
    for (size_t b = 40; b < 48; ++b)
    {
        directory = directory << 8 | header[b];
    }
    CHECK(!memcmp(header, "LITRYNU3", 8) && directory == entries * 16);
    CHECK(out->length == length);
    CHECK(litryn_vector_append(out, "", 1) == LITRYN_OK);
    --out->length;
    return true;
}

static inline litryn_result snapshot_read(void *user, const litryn_section_segment *segment,
                                          size_t entry, const unsigned char **bytes)
{
    const litryn_live_snapshot *const *s = user;
    return litryn_live_snapshot_entry_bytes(*s, segment, entry, bytes);
}

/* A session snapshot's paint, whole. */
static inline bool snapshot_whole(const litryn_live_snapshot *s, litryn_vector *out)
{
    if (s->segment_count)
    {
        CHECK(s->html_length == 48);
        return sections_join(s->html, s->segments, s->segment_count, s->sections_length,
                             snapshot_read, &s, out);
    }
    CHECK(whole_join(s->html, s->html_length, s->pieces, s->piece_count, sizeof(litryn_live_piece),
                     offsetof(litryn_live_piece, at), offsetof(litryn_live_piece, length),
                     offsetof(litryn_live_piece, bytes), offsetof(litryn_live_piece, base64), out));
    CHECK(!s->piece_count || out->length == s->sections_length);
    return true;
}

static inline litryn_result publication_read(void *user, const litryn_section_segment *segment,
                                             size_t entry, const unsigned char **bytes)
{
    return litryn_native_publication_entry_bytes(user, segment, entry, bytes);
}

/* A serialized publication's output, whole. */
static inline bool publication_whole(litryn_native_publication *p, litryn_vector *out)
{
    const unsigned char *header;
    litryn_section_segment *const *segments;
    size_t segment_count;
    size_t sections_length;
    if (litryn_native_publication_sections(p, &header, &segments, &segment_count,
                                           &sections_length) == LITRYN_OK)
    {
        return sections_join(header, segments, segment_count, sections_length, publication_read, p,
                             out);
    }
    const unsigned char *html;
    size_t length;
    const litryn_section_piece *pieces;
    size_t count;
    size_t total;
    CHECK(litryn_native_publication_html(p, &html, &length) == LITRYN_OK &&
          litryn_native_publication_pieces(p, &pieces, &count, &total) == LITRYN_OK);
    CHECK(whole_join(html, length, pieces, count, sizeof(litryn_section_piece),
                     offsetof(litryn_section_piece, at), offsetof(litryn_section_piece, length),
                     offsetof(litryn_section_piece, bytes), offsetof(litryn_section_piece, base64),
                     out));
    CHECK(out->length == total);
    return true;
}

/* The first occurrence of text in bytes [from, end) of a whole output (which holds NULs), or
 * NULL. */
static inline const char *whole_find(const litryn_vector *whole, const char *from, const char *text)
{
    const char *end = (const char *)whole->data + whole->length;
    const size_t n = strlen(text);
    for (const char *at = from; at && n <= (size_t)(end - at); ++at)
    {
        at = memchr(at, text[0], (size_t)(end - at) - n + 1);
        if (!at || !memcmp(at, text, n))
        {
            return at;
        }
    }
    return NULL;
}

/* Page p's paint in a whole output: its section's svg, or empty when the section paints none.
 * Searched from `*from` (the output's start when NULL), left at page p's section, so a walk over
 * ascending pages reads the output once. */
static inline bool page_paint_from(const litryn_vector *whole, const char **from, size_t p,
                                   const unsigned char **at, size_t *n)
{
    char tag[48];
    snprintf(tag, sizeof(tag), "<section data-page=\"%zu\"", p);
    const char *section = whole_find(whole, *from ? *from : (const char *)whole->data, tag);
    CHECK(section);
    *from = section;
    const char *end = whole_find(whole, section, "</section>");
    const char *svg = whole_find(whole, section, "<svg class=\"page\"");
    CHECK(end);
    *at = (const unsigned char *)(svg && svg < end ? svg : end);
    *n = svg && svg < end ? (size_t)(whole_find(whole, svg, "</svg>") - svg) : 0;
    return true;
}

static inline bool page_paint(const litryn_vector *whole, size_t p, const unsigned char **at,
                              size_t *n)
{
    const char *from = NULL;
    return page_paint_from(whole, &from, p, at, n);
}

/* The pages a whole sections output holds. */
static inline size_t sections_pages(const litryn_vector *whole)
{
    size_t pages = 0;
    for (const char *at = (const char *)whole->data;; ++pages)
    {
        char tag[48];
        snprintf(tag, sizeof(tag), "<section data-page=\"%zu\"", pages);
        if (!(at = whole_find(whole, at, tag)))
        {
            return pages;
        }
    }
}

/* Each page's state word in a whole sections output's page table (PUBLISHING "Update
 * transport"), its runs read out: 1 exact, 0 pending, 4 pending and blank. */
static inline size_t table_word(const unsigned char *at)
{
    size_t value = 0;
    for (size_t j = 0; j < 8; ++j)
    {
        value = value * 256 + at[j];
    }
    return value;
}

static inline bool page_states(const litryn_vector *whole, size_t pages, unsigned char *states)
{
    const unsigned char *b = whole->data;
    size_t lengths[5] = {0};
    CHECK(whole->length > 48);
    for (size_t i = 0; i < 5; ++i)
    {
        for (size_t j = 0; j < 8; ++j)
        {
            lengths[i] = lengths[i] * 256 + b[8 + i * 8 + j];
        }
    }
    const size_t at = 48 + lengths[0] + lengths[1] + lengths[2];
    const size_t runs = table_word(b + at + 8);
    CHECK(table_word(b + at) == pages && runs <= pages &&
          at + 16 + 16 * runs + lengths[4] == whole->length);
    size_t page = 0;
    for (size_t r = 0; r < runs; ++r)
    {
        const size_t n = table_word(b + at + 16 + 16 * r);
        const size_t word = table_word(b + at + 24 + 16 * r);
        CHECK(n && n <= pages - page && word < 256 && (!r || word != states[page - 1]));
        memset(states + page, (int)word, n);
        page += n;
    }
    CHECK(page == pages);
    return true;
}

/* Occurrences of text in a whole output. */
static inline size_t whole_count(const litryn_vector *whole, const char *text)
{
    const size_t n = strlen(text);
    size_t found = 0;
    for (size_t i = 0; i + n <= whole->length; ++i)
    {
        found += !memcmp((const unsigned char *)whole->data + i, text, n);
    }
    return found;
}

/* Occurrences of text in a session snapshot's whole paint; SIZE_MAX when it cannot be joined. */
static inline size_t snapshot_count(const litryn_live_snapshot *s, const char *text)
{
    litryn_vector whole;
    if (!snapshot_whole(s, &whole))
    {
        return SIZE_MAX;
    }
    const size_t found = whole_count(&whole, text);
    litryn_vector_destroy(&whole);
    return found;
}

/* The caret or selection a publication places, as its output tells the page (native_relocation.c):
 * the target and its stop, `focus` the stop of a selection's other end, SIZE_MAX for a caret, and
 * whether the view follows it. */
typedef struct test_relocation
{
    size_t target, stop, focus;
    bool reveal;
} test_relocation;

/* That of a session's snapshot; false where the publication places none. */
static inline bool snapshot_relocation(const litryn_live_snapshot *s, test_relocation *out)
{
    litryn_vector whole;
    *out = (test_relocation){SIZE_MAX, SIZE_MAX, SIZE_MAX, false};
    CHECK(snapshot_whole(s, &whole) && litryn_vector_append(&whole, "", 1) == LITRYN_OK);
    const char *at = whole_find(&whole, whole.data, "\"relocation\":[");
    const char *other = at ? whole_find(&whole, at, "\"relocationFocus\":") : NULL;
    unsigned long long target = 0, stop = 0, focus = 0;
    const bool found = at && sscanf(at, "\"relocation\":[%llu,%llu]", &target, &stop) == 2;
    if (found)
    {
        const bool range = other && sscanf(other, "\"relocationFocus\":%llu", &focus) == 1;
        *out = (test_relocation){(size_t)target, (size_t)stop, range ? (size_t)focus : SIZE_MAX,
                                 whole_find(&whole, at, "\"relocationReveal\":true") != NULL};
    }
    litryn_vector_destroy(&whole);
    return found;
}
#endif
