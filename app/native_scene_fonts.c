/* The faces reflowable output embeds (OUTPUT "HTML and EPUB"). Each face value a reading story's
 * glyphs are drawn in collects the scalars of the clusters it draws; a face of a family the style
 * sheet names, which its own bytes say a document may embed and subset under the SIL Open Font
 * License, is cut to those scalars, pinned to its instance, and renamed: a subset is a Modified
 * Version, which takes no Reserved Font Name, so every embedded face is called "Litryn Face N". */
#include "native_scene_fonts.h"
#include "sfnt_names.h"
#include "text_svg_web_fonts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FACES_TRY(x) \
    do \
    { \
        const litryn_result faces_status_ = (x); \
        if (faces_status_ != LITRYN_OK) \
        { \
            return faces_status_; \
        } \
    } while (0)

/* One bit for each Unicode scalar. */
#define SCALAR_BYTES (0x110000u / 8u)

void litryn_native_seen_faces_release(litryn_allocator a, litryn_vector *seen)
{
    litryn_native_seen_face *faces = seen->data;
    for (size_t i = 0; i < seen->length; ++i)
    {
        litryn_deallocate(a, faces[i].bits, SCALAR_BYTES, 1);
    }
    litryn_vector_destroy(seen);
}

/* The next scalar of UTF-8 `text` from *at; a malformed byte is skipped as none (UINT32_MAX). */
static uint32_t next_scalar(const unsigned char *text, size_t length, size_t *at)
{
    const unsigned char c = text[(*at)++];
    if (c < 0x80u)
    {
        return c;
    }
    const size_t more = c >= 0xf0u && c < 0xf5u ? 3 : c >= 0xe0u ? 2 : c >= 0xc2u ? 1 : 0;
    if (!more || c >= 0xf5u || more > length - *at)
    {
        return UINT32_MAX;
    }
    uint32_t scalar = c & (0x3fu >> more);
    for (size_t k = 0; k < more; ++k)
    {
        if ((text[*at + k] & 0xc0u) != 0x80u)
        {
            return UINT32_MAX;
        }
        scalar = scalar << 6 | (text[*at + k] & 0x3fu);
    }
    *at += more;
    const uint32_t least[4] = {0, 0x80u, 0x800u, 0x10000u};
    return scalar < least[more] || scalar > 0x10ffffu || (scalar >= 0xd800u && scalar < 0xe000u)
               ? UINT32_MAX
               : scalar;
}

/* The index of the face record for `face`, made when first drawn. */
static litryn_result seen_of(litryn_allocator a, litryn_vector *seen, litryn_u64 face, size_t story,
                             size_t *out)
{
    litryn_native_seen_face *faces = seen->data;
    for (size_t i = 0; i < seen->length; ++i)
    {
        if (faces[i].face == face)
        {
            *out = i;
            return LITRYN_OK;
        }
    }
    litryn_native_seen_face made = {.face = face, .child = story};
    litryn_result r = litryn_allocate(a, SCALAR_BYTES, 1, (void **)&made.bits);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(made.bits, 0, SCALAR_BYTES);
    r = litryn_vector_push(seen, &made, sizeof(made));
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, made.bits, SCALAR_BYTES, 1);
        return r;
    }
    *out = seen->length - 1;
    return LITRYN_OK;
}

/* The faces clusters [first, end) of story `story`'s display are drawn in, with their scalars, the
 * display's text being `all` (litryn_text_display_copy_text). */
static litryn_result clusters_see(const litryn_text_display_view *d, const unsigned char *all,
                                  size_t first, size_t end, size_t story, litryn_allocator a,
                                  litryn_vector *seen)
{
    for (size_t i = first; i < end; ++i)
    {
        const litryn_text_display_cluster cluster = litryn_text_display_cluster_at(d, i);
        if (cluster.geometry.suppressed || !cluster.text_length || !cluster.geometry.glyph_count ||
            cluster.text_start >= d->display_length)
        {
            continue;
        }
        const size_t available = d->display_length - cluster.text_start;
        const unsigned char *text = all + cluster.text_start;
        const size_t length = cluster.text_length < available ? cluster.text_length : available;
        litryn_u64 last = UINT64_MAX;
        for (size_t g = 0; g < cluster.geometry.glyph_count; ++g)
        {
            const litryn_text_draw draw =
                litryn_text_display_draw_at(d, cluster.geometry.first_glyph + g);
            const litryn_u64 face = litryn_font_face_outlines(draw.geometry.face.value);
            if (face == last)
            {
                continue;
            }
            last = face;
            size_t index = 0;
            FACES_TRY(seen_of(a, seen, face, story, &index));
            litryn_native_seen_face *f = (litryn_native_seen_face *)seen->data + index;
            for (size_t at = 0; at < length;)
            {
                const uint32_t scalar = next_scalar(text, length, &at);
                /* An object's U+FFFC and the controls are no text a face sets. */
                if (scalar == UINT32_MAX || scalar < 0x20u || scalar == 0xfffcu)
                {
                    continue;
                }
                const unsigned char bit = (unsigned char)(1u << (scalar & 7u));
                f->count += !(f->bits[scalar >> 3] & bit);
                f->bits[scalar >> 3] |= bit;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_faces_see(const litryn_native_scene *s, litryn_allocator a,
                                            size_t first, size_t count, litryn_vector *seen)
{
    if (!s || !seen || seen->element_size != sizeof(litryn_native_seen_face) ||
        first > s->bleed.length || count > s->bleed.length - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const child *children = s->children.data;
    litryn_vector text;
    FACES_TRY(litryn_vector_init(&text, a, 1, 1));
    litryn_result r = LITRYN_OK;
    for (size_t c = 0; r == LITRYN_OK && c < s->single_story_count; ++c)
    {
        const litryn_text_display_view *d = &children[c].display;
        bool read = false; /* Its text, once one of the pages shows some of it. */
        for (size_t p = first; r == LITRYN_OK && p < first + count; ++p)
        {
            const size_t own = litryn_text_stand_own(children[c].stand, p).own;
            if (own >= d->page_count)
            {
                continue;
            }
            const litryn_text_display_page_records *on = litryn_text_display_records_at(d, own);
            if (!on->cluster_count)
            {
                continue;
            }
            if (!read)
            {
                r = litryn_vector_reserve(&text, d->display_length);
                r = r == LITRYN_OK ? litryn_text_display_copy_text(d, text.data) : r;
                read = true;
            }
            r = r == LITRYN_OK ? clusters_see(d, text.data, on->first_cluster,
                                              on->first_cluster + on->cluster_count, c, a, seen)
                               : r;
        }
    }
    litryn_vector_destroy(&text);
    return r;
}

/* The family of `families` face bytes `font` are of, SIZE_MAX for none. */
static size_t family_of(const unsigned char *font, size_t length,
                        const litryn_native_family *families, size_t count)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (litryn_sfnt_family_is(font, length, (const char *)families[k].name, families[k].length))
        {
            return k;
        }
    }
    return SIZE_MAX;
}

/* Face f embedded, appended to `out`, or nothing where its licence or the subsetter refuses it. */
static litryn_result embed(const litryn_native_scene *s, litryn_allocator a,
                           const litryn_native_seen_face *f, const litryn_native_family *families,
                           size_t family_count, size_t *budget, litryn_vector *out)
{
    const litryn_text_display_view *d = &((const child *)s->children.data)[f->child].display;
    litryn_font_resource resource;
    litryn_sfnt_licence licence;
    if (!f->count || !d->resources ||
        litryn_font_resources_get(d->resources, d->resource_namespace, f->face, &resource) !=
            LITRYN_OK ||
        litryn_sfnt_licence_read(resource.bytes, resource.length, &licence) != LITRYN_OK ||
        !licence.open_font_licence || !licence.embeddable || !licence.subsettable)
    {
        return LITRYN_OK;
    }
    const size_t family = family_of(resource.bytes, resource.length, families, family_count);
    if (family == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    uint32_t *scalars = NULL;
    FACES_TRY(
        litryn_allocate(a, f->count * sizeof(uint32_t), _Alignof(uint32_t), (void **)&scalars));
    size_t n = 0;
    for (uint32_t c = 0; c < 0x110000u && n < f->count; ++c)
    {
        if (f->bits[c >> 3] & (1u << (c & 7u)))
        {
            scalars[n++] = c;
        }
    }
    litryn_vector subset;
    litryn_result r = litryn_vector_init(&subset, a, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_text_svg_web_subset(&resource, f->face, scalars, n, &subset);
        /* A face the subsetter refuses is left to the reader's faces. */
        r = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    litryn_deallocate(a, scalars, f->count * sizeof(uint32_t), _Alignof(uint32_t));
    /* Its weight: the instance's for a variable face, the regular instance 400; else its own. */
    const litryn_u32 instance = litryn_font_face_instance(f->face);
    const unsigned weight = instance ? ((instance & 0x3ffu) ? (unsigned)(instance & 0x3ffu) : 400u)
                                     : (licence.variable ? 400u : licence.weight);
    litryn_native_web_face made = {.family = family,
                                   .weight = weight,
                                   .italic = licence.italic,
                                   .cff = subset.length >= 4 && !memcmp(subset.data, "OTTO", 4)};
    if (r == LITRYN_OK && subset.length)
    {
        char name[48];
        snprintf(name, sizeof(name), "Litryn Face %zu", family + 1);
        const char *style = weight >= 600 ? (licence.italic ? "Bold Italic" : "Bold")
                                          : (licence.italic ? "Italic" : "Regular");
        r = litryn_vector_init(&made.bytes, a, 1, 1);
        r = r == LITRYN_OK
                ? litryn_sfnt_rename(subset.data, subset.length, name, style, &made.bytes)
                : r;
        r = r == LITRYN_OK && made.bytes.length > *budget ? LITRYN_ERROR_LIMIT : r;
        if (r == LITRYN_OK)
        {
            *budget -= made.bytes.length;
            r = litryn_vector_push(out, &made, sizeof(made));
        }
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&made.bytes);
        }
    }
    litryn_vector_destroy(&subset);
    return r;
}

static int by_face(const void *x, const void *y)
{
    const litryn_u64 a = ((const litryn_native_seen_face *)x)->face;
    const litryn_u64 b = ((const litryn_native_seen_face *)y)->face;
    return (a > b) - (a < b);
}

litryn_result litryn_native_scene_web_faces(const litryn_native_scene *s, litryn_allocator a,
                                            litryn_vector *seen,
                                            const litryn_native_family *families,
                                            size_t family_count, size_t limit, litryn_vector *out)
{
    if (!s || !seen || !out || (family_count && !families) ||
        out->element_size != sizeof(litryn_native_web_face))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!family_count)
    {
        return LITRYN_OK;
    }
    const size_t held = out->length;
    litryn_result r = LITRYN_OK;
    if (seen->length)
    {
        qsort(seen->data, seen->length, sizeof(litryn_native_seen_face), by_face);
    }
    size_t budget = limit;
    for (size_t i = 0; r == LITRYN_OK && i < seen->length; ++i)
    {
        r = embed(s, a, (const litryn_native_seen_face *)seen->data + i, families, family_count,
                  &budget, out);
    }
    if (r != LITRYN_OK)
    {
        litryn_native_web_face *faces = out->data;
        for (size_t i = held; i < out->length; ++i)
        {
            litryn_vector_destroy(&faces[i].bytes);
        }
        out->length = held;
    }
    return r;
}

void litryn_native_web_faces_release(litryn_vector *faces)
{
    litryn_native_web_face *f = faces ? faces->data : NULL;
    for (size_t i = 0; f && i < faces->length; ++i)
    {
        litryn_vector_destroy(&f[i].bytes);
    }
    litryn_vector_destroy(faces);
}
