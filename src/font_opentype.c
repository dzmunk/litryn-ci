#include "font_opentype_internal.h"
#include <hb-ot.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>

typedef struct provided_face
{
    hb_font_t *font;
    char *family;
    size_t family_length;
    unsigned weight, style;
} provided_face;

struct litryn_font_opentype
{
    litryn_allocator allocator;
    litryn_font_resources *resources;
    provided_face *faces;
    size_t count;
};

static bool table(hb_face_t *face, hb_tag_t tag)
{
    hb_blob_t *b = hb_face_reference_table(face, tag);
    bool present = hb_blob_get_length(b) != 0;
    hb_blob_destroy(b);
    return present;
}

litryn_result litryn_font_opentype_open(const litryn_font_resource *r, hb_font_t **out)
{
    if (!r || !out || !r->bytes || !r->length || r->length > UINT_MAX || r->face_index > 65535)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_blob_t *blob = hb_blob_create_or_fail((const char *)r->bytes, (unsigned)r->length,
                                             HB_MEMORY_MODE_READONLY, NULL, NULL);
    if (!blob)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (r->face_index >= hb_face_count(blob))
    {
        hb_blob_destroy(blob);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_face_t *face = hb_face_create(blob, r->face_index);
    hb_blob_destroy(blob);
    if (face == hb_face_get_empty())
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    const unsigned upem = hb_face_get_upem(face);
    const unsigned glyphs = hb_face_get_glyph_count(face);
    bool ok =
        upem && upem <= INT_MAX && glyphs && (!r->units_per_em || upem == r->units_per_em) &&
        (!r->glyph_count || glyphs == r->glyph_count) &&
        (table(face, HB_TAG('g', 'l', 'y', 'f')) || table(face, HB_TAG('C', 'F', 'F', ' '))) &&
        !hb_ot_var_has_data(face) && !hb_ot_color_has_layers(face) &&
        !hb_ot_color_has_paint(face) && !hb_ot_color_has_svg(face) && !hb_ot_color_has_png(face) &&
        !table(face, HB_TAG('s', 'b', 'i', 'x')) && !table(face, HB_TAG('E', 'B', 'D', 'T'));
    if (!ok)
    {
        hb_face_destroy(face);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = hb_font_create(face);
    hb_face_destroy(face);
    if (font == hb_font_get_empty())
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_ot_font_set_funcs(font);
    hb_font_set_scale(font, (int)upem, (int)upem);
    hb_font_make_immutable(font);
    *out = font;
    return LITRYN_OK;
}

void litryn_font_opentype_destroy(litryn_font_opentype *r)
{
    if (!r)
    {
        return;
    }
    for (size_t i = 0; r->faces && i < r->count; ++i)
    {
        hb_font_destroy(r->faces[i].font);
        if (r->faces[i].family)
        {
            litryn_deallocate(r->allocator, r->faces[i].family, r->faces[i].family_length, 1);
        }
    }
    if (r->faces)
    {
        litryn_deallocate(r->allocator, r->faces, r->count * sizeof(*r->faces),
                          _Alignof(provided_face));
    }
    litryn_font_resources_destroy(r->resources);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_font_opentype));
}

litryn_result litryn_font_opentype_create_faces(litryn_allocator a, litryn_u64 identity,
                                                const litryn_font_opentype_face *faces,
                                                size_t count, litryn_font_resource_limits limits,
                                                litryn_font_opentype **out)
{
    if (!faces || !count || count > SIZE_MAX / sizeof(litryn_font_resource) || !out || !identity ||
        limits.faces < count || !limits.bytes || !limits.storage_bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t names = sizeof(litryn_font_opentype) + count * sizeof(provided_face);
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (!faces[i].family || !faces[i].family_length || faces[i].family_length > 1024)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        names += faces[i].family_length;
        if (faces[i].file.length > limits.bytes - bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        bytes += faces[i].file.length;
    }
    if (limits.storage_bytes <= names)
    {
        return LITRYN_ERROR_LIMIT;
    }
    limits.storage_bytes -= names;
    litryn_font_opentype *r = NULL;
    litryn_result s = litryn_allocate(a, sizeof(*r), _Alignof(litryn_font_opentype), (void **)&r);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *r = (litryn_font_opentype){.allocator = a};
    void *table = NULL;
    s = litryn_allocate(a, count * sizeof(provided_face), _Alignof(provided_face), &table);
    if (s == LITRYN_OK)
    {
        r->faces = table;
        r->count = count;
        memset(r->faces, 0, count * sizeof(*r->faces));
    }
    /* Each face's descriptor, sized to the faces (ROADMAP D11). */
    litryn_font_resource *descriptors = NULL;
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, count * sizeof(*descriptors), _Alignof(litryn_font_resource),
                            (void **)&descriptors);
    }
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        void *name = NULL;
        s = litryn_allocate(a, faces[i].family_length, 1, &name);
        if (s == LITRYN_OK)
        {
            memcpy(name, faces[i].family, faces[i].family_length);
            r->faces[i].family = name;
            r->faces[i].family_length = faces[i].family_length;
            r->faces[i].weight = faces[i].weight;
            r->faces[i].style = faces[i].style;
        }
        hb_font_t *font = NULL;
        if (s == LITRYN_OK)
        {
            s = litryn_font_opentype_open(&faces[i].file, &font);
        }
        if (s == LITRYN_OK)
        {
            descriptors[i] = faces[i].file;
            descriptors[i].units_per_em = hb_face_get_upem(hb_font_get_face(font));
            descriptors[i].glyph_count = hb_face_get_glyph_count(hb_font_get_face(font));
            hb_font_destroy(font);
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_font_resources_create(a, identity, descriptors, count, limits, &r->resources);
    }
    if (descriptors)
    {
        litryn_deallocate(a, descriptors, count * sizeof(*descriptors),
                          _Alignof(litryn_font_resource));
    }
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        litryn_font_resource resource;
        s = litryn_font_resources_get(r->resources, identity, i + 1, &resource);
        if (s == LITRYN_OK)
        {
            s = litryn_font_opentype_open(&resource, &r->faces[i].font);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_font_opentype_destroy(r);
        return s;
    }
    *out = r;
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_create(litryn_allocator a, litryn_u64 identity,
                                          const char *family, size_t length,
                                          const litryn_font_resource files[4],
                                          litryn_font_resource_limits limits,
                                          litryn_font_opentype **out)
{
    if (!family || !files || limits.faces < 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_opentype_face faces[4];
    for (size_t i = 0; i < 4; ++i)
    {
        faces[i] = (litryn_font_opentype_face){
            family, length, i & 1 ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
            i & 2 ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE, files[i]};
    }
    return litryn_font_opentype_create_faces(a, identity, faces, 4, limits, out);
}

litryn_font_resources *litryn_font_opentype_resources(const litryn_font_opentype *r)
{
    return r ? r->resources : NULL;
}

litryn_result litryn_font_opentype_resolve(void *user, const litryn_typesetting_font_request *q,
                                           litryn_typesetting_font *out)
{
    litryn_font_opentype *r = user;
    if (!r || !q || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_typesetting_font result = {0};
    size_t index = r->count;
    for (size_t i = 0; i < r->count && index == r->count; ++i)
    {
        if (q->key.family.length == r->faces[i].family_length &&
            !memcmp(q->family, r->faces[i].family, r->faces[i].family_length) &&
            q->key.weight == r->faces[i].weight && q->key.style == r->faces[i].style)
        {
            index = i;
        }
    }
    if (index == r->count)
    {
        *out = result;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < q->scalar_count; ++i)
    {
        litryn_u32 scalar = q->domain == LITRYN_TYPESETTING_DISPLAY ? q->display_scalars[i].value
                                                                    : q->scalars[i].value;
        /* A tab is set as a space whose advance its line decides (LANGUAGE_12 §4). */
        scalar = scalar == '\t' ? ' ' : scalar;
        hb_codepoint_t glyph;
        if (!hb_font_get_nominal_glyph(r->faces[index].font, scalar, &glyph))
        {
            *out = result;
            return LITRYN_OK;
        }
    }
    *out = (litryn_typesetting_font){true, {index + 1}, r->faces[index].font};
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_metrics(void *user,
                                           const litryn_line_geometry_font_metrics_request *q,
                                           litryn_line_geometry_font_metrics *out)
{
    litryn_font_opentype *r = user;
    if (!r || !q || !out || !q->face.value || q->face.value > r->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = r->faces[q->face.value - 1].font;
    hb_font_extents_t e;
    if (q->units_per_em != hb_face_get_upem(hb_font_get_face(font)) ||
        !hb_font_get_h_extents(font, &e) || e.ascender < 0 || e.descender > 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_geometry_font_metrics){e.ascender, -(int64_t)e.descender};
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_face_metrics(void *user, litryn_typesetting_face face,
                                                litryn_typesetting_face_metrics *out)
{
    litryn_font_opentype *r = user;
    if (!r || !out || !face.value || face.value > r->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = r->faces[face.value - 1].font;
    hb_font_extents_t e;
    if (!hb_font_get_h_extents(font, &e) || e.ascender < 0 || e.descender > 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_position_t height = 0;
    if (!hb_ot_metrics_get_position(font, HB_OT_METRICS_TAG_CAP_HEIGHT, &height) || height < 0)
    {
        height = 0;
    }
    hb_position_t x_height = 0;
    if (!hb_ot_metrics_get_position(font, HB_OT_METRICS_TAG_X_HEIGHT, &x_height) || x_height < 0)
    {
        x_height = 0;
    }
    /* The face's own space: its nominal glyph's advance, unshaped and unexpanded. */
    hb_codepoint_t space = 0;
    const int64_t space_advance = hb_font_get_nominal_glyph(font, 0x20, &space)
                                      ? hb_font_get_glyph_h_advance(font, space)
                                      : 0;
    *out =
        (litryn_typesetting_face_metrics){.units_per_em = hb_face_get_upem(hb_font_get_face(font)),
                                          .cap_height = height,
                                          .ascent = e.ascender,
                                          .descent = -(int64_t)e.descender,
                                          .space_advance = space_advance > 0 ? space_advance : 0,
                                          .x_height = x_height};
    return LITRYN_OK;
}

/* Whether the lookups of `feature` in the face's GSUB substitute the nominal glyph of every
 * character of `utf8` but spaces and controls; false when the face lacks one of them. */
static litryn_result covers(hb_font_t *font, hb_tag_t feature, const unsigned char *utf8,
                            size_t length, bool *out)
{
    *out = false;
    hb_face_t *face = hb_font_get_face(font);
    const hb_tag_t features[] = {feature, HB_TAG_NONE};
    hb_set_t *lookups = hb_set_create();
    hb_ot_layout_collect_lookups(face, HB_OT_TAG_GSUB, NULL, NULL, features, lookups);
    if (!hb_set_allocation_successful(lookups))
    {
        hb_set_destroy(lookups);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    /* The characters as the pinned HarfBuzz decodes them; a malformed byte is U+FFFD. */
    hb_buffer_t *text = hb_buffer_create();
    hb_buffer_add_utf8(text, (const char *)utf8, (int)length, 0, (int)length);
    if (!hb_buffer_allocation_successful(text))
    {
        hb_buffer_destroy(text);
        hb_set_destroy(lookups);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    unsigned count = 0;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(text, &count);
    bool all = !hb_set_is_empty(lookups);
    for (unsigned i = 0; all && i < count; ++i)
    {
        const hb_codepoint_t scalar = info[i].codepoint;
        const hb_unicode_general_category_t category =
            hb_unicode_general_category(hb_unicode_funcs_get_default(), scalar);
        if (category == HB_UNICODE_GENERAL_CATEGORY_SPACE_SEPARATOR ||
            category == HB_UNICODE_GENERAL_CATEGORY_CONTROL || scalar == 0xFFFC)
        {
            continue;
        }
        hb_codepoint_t glyph = 0;
        bool substituted = false;
        if (hb_font_get_nominal_glyph(font, scalar, &glyph))
        {
            for (hb_codepoint_t lookup = HB_SET_VALUE_INVALID;
                 !substituted && hb_set_next(lookups, &lookup);)
            {
                substituted = hb_ot_layout_lookup_would_substitute(face, lookup, &glyph, 1, false);
            }
        }
        all = substituted;
    }
    hb_buffer_destroy(text);
    hb_set_destroy(lookups);
    *out = all;
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_script_glyphs(void *user, litryn_typesetting_face face,
                                                 unsigned position, const unsigned char *utf8,
                                                 size_t length, unsigned *out_feature)
{
    litryn_font_opentype *r = user;
    if (!r || !out_feature || !face.value || face.value > r->count || (!utf8 && length) ||
        length > INT_MAX ||
        (position != LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT &&
         position != LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = r->faces[face.value - 1].font;
    *out_feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    bool all = false;
    if (position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT)
    {
        litryn_result status = covers(font, HB_TAG('s', 'u', 'p', 's'), utf8, length, &all);
        *out_feature = status == LITRYN_OK && all ? LITRYN_TYPOGRAPHY_FEATURE_SUPS : *out_feature;
        return status;
    }
    litryn_result status = covers(font, HB_TAG('s', 'u', 'b', 's'), utf8, length, &all);
    if (status == LITRYN_OK && all)
    {
        *out_feature = LITRYN_TYPOGRAPHY_FEATURE_SUBS;
        return LITRYN_OK;
    }
    if (status == LITRYN_OK)
    {
        status = covers(font, HB_TAG('s', 'i', 'n', 'f'), utf8, length, &all);
        *out_feature = status == LITRYN_OK && all ? LITRYN_TYPOGRAPHY_FEATURE_SINF : *out_feature;
    }
    return status;
}

static unsigned be16(const unsigned char *p)
{
    return (unsigned)p[0] * 256 + p[1];
}

static litryn_u32 be32(const unsigned char *p)
{
    return (litryn_u32)be16(p) * 65536 + be16(p + 2);
}

/* A zero-callback draw requires independent empty-glyph evidence.
 * The pinned glyf provider can return true after scratch allocation failure. */
litryn_result litryn_font_opentype_empty(hb_font_t *font, litryn_u32 glyph, bool *out)
{
    if (!font || !out || glyph >= hb_face_get_glyph_count(hb_font_get_face(font)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_face_t *face = hb_font_get_face(font);
    if (!table(face, HB_TAG('g', 'l', 'y', 'f')))
    {
        hb_glyph_extents_t extents;
        if (!hb_font_get_glyph_extents(font, glyph, &extents))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = extents.width == 0 && extents.height == 0;
        return LITRYN_OK;
    }
    hb_blob_t *head = hb_face_reference_table(face, HB_TAG('h', 'e', 'a', 'd'));
    hb_blob_t *loca = hb_face_reference_table(face, HB_TAG('l', 'o', 'c', 'a'));
    hb_blob_t *glyf = hb_face_reference_table(face, HB_TAG('g', 'l', 'y', 'f'));
    unsigned hn;
    unsigned ln;
    unsigned gn;
    const unsigned char *h = (const unsigned char *)hb_blob_get_data(head, &hn);
    const unsigned char *l = (const unsigned char *)hb_blob_get_data(loca, &ln);
    const unsigned char *g = (const unsigned char *)hb_blob_get_data(glyf, &gn);
    litryn_result status = LITRYN_ERROR_INVALID_ARGUMENT;
    if (hn >= 54 && be16(h + 50) <= 1)
    {
        size_t stride = be16(h + 50) ? 4 : 2;
        if ((litryn_u64)glyph + 2 <= ln / stride)
        {
            const unsigned char *p = l + (size_t)glyph * stride;
            litryn_u32 start = stride == 4 ? be32(p) : be16(p) * 2;
            litryn_u32 end = stride == 4 ? be32(p + stride) : be16(p + stride) * 2;
            if (start <= end && end <= gn && (start == end || end - start >= 10))
            {
                *out = start == end || be16(g + start) == 0;
                status = LITRYN_OK;
            }
        }
    }
    hb_blob_destroy(head);
    hb_blob_destroy(loca);
    hb_blob_destroy(glyf);
    return status;
}

/* The maths face (math_layout.h) of a face with an OpenType MATH table, read through the pinned
 * HarfBuzz's hb-ot-math: constants, italic corrections, top accent attachments, glyph variants
 * and assemblies, and `ssty` script alternates. */
static litryn_result math_glyph(void *user, litryn_u32 codepoint, litryn_u32 *glyph, bool *found)
{
    hb_codepoint_t g = 0;
    *found = hb_font_get_nominal_glyph(user, codepoint, &g);
    *glyph = *found ? g : 0;
    return LITRYN_OK;
}

static litryn_result math_info(void *user, litryn_u32 glyph, litryn_math_glyph_info *out)
{
    hb_font_t *font = user;
    if (glyph >= hb_face_get_glyph_count(hb_font_get_face(font)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_glyph_extents_t e = {0};
    if (!hb_font_get_glyph_extents(font, glyph, &e))
    {
        e = (hb_glyph_extents_t){0};
    }
    *out = (litryn_math_glyph_info){
        .advance = hb_font_get_glyph_h_advance(font, glyph),
        .x_min = e.x_bearing,
        .x_max = (int64_t)e.x_bearing + e.width,
        .y_max = e.y_bearing,
        .y_min = (int64_t)e.y_bearing + e.height,
        .italic = hb_ot_math_get_glyph_italics_correction(font, glyph),
        /* HarfBuzz gives half the advance where the table gives no attachment. */
        .accent = hb_ot_math_get_glyph_top_accent_attachment(font, glyph),
        .has_accent = true};
    return LITRYN_OK;
}

static litryn_result math_variants(void *user, litryn_u32 glyph, bool vertical,
                                   litryn_math_variant out[LITRYN_MATH_VARIANTS], size_t *count)
{
    hb_ot_math_glyph_variant_t v[LITRYN_MATH_VARIANTS];
    unsigned n = LITRYN_MATH_VARIANTS;
    hb_ot_math_get_glyph_variants(user, glyph, vertical ? HB_DIRECTION_BTT : HB_DIRECTION_LTR, 0,
                                  &n, v);
    for (unsigned i = 0; i < n; ++i)
    {
        out[i] = (litryn_math_variant){v[i].glyph, v[i].advance};
    }
    *count = n;
    return LITRYN_OK;
}

static litryn_result math_assembly(void *user, litryn_u32 glyph, bool vertical,
                                   litryn_math_part out[LITRYN_MATH_PARTS], size_t *count)
{
    hb_ot_math_glyph_part_t p[LITRYN_MATH_PARTS];
    unsigned n = LITRYN_MATH_PARTS;
    hb_position_t italic = 0;
    const unsigned total = hb_ot_math_get_glyph_assembly(
        user, glyph, vertical ? HB_DIRECTION_BTT : HB_DIRECTION_LTR, 0, &n, p, &italic);
    *count = 0;
    if (total > LITRYN_MATH_PARTS)
    {
        return LITRYN_OK; /* More parts than a delimiter has: the largest variant stands. */
    }
    for (unsigned i = 0; i < n; ++i)
    {
        out[i] =
            (litryn_math_part){.glyph = p[i].glyph,
                               .start_connector = p[i].start_connector_length,
                               .end_connector = p[i].end_connector_length,
                               .full_advance = p[i].full_advance,
                               .extender = (p[i].flags & HB_OT_MATH_GLYPH_PART_FLAG_EXTENDER) != 0};
    }
    *count = n;
    return LITRYN_OK;
}

static litryn_result math_script_glyph(void *user, litryn_u32 glyph, unsigned level,
                                       litryn_u32 *out)
{
    hb_font_t *font = user;
    hb_face_t *face = hb_font_get_face(font);
    *out = glyph;
    const hb_tag_t features[] = {HB_TAG('s', 's', 't', 'y'), HB_TAG_NONE};
    hb_set_t *lookups = hb_set_create();
    hb_ot_layout_collect_lookups(face, HB_OT_TAG_GSUB, NULL, NULL, features, lookups);
    if (!hb_set_allocation_successful(lookups))
    {
        hb_set_destroy(lookups);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    bool done = false;
    for (hb_codepoint_t lookup = HB_SET_VALUE_INVALID; !done && hb_set_next(lookups, &lookup);)
    {
        hb_codepoint_t alternates[2];
        unsigned n = 2;
        hb_ot_layout_lookup_get_glyph_alternates(face, lookup, glyph, 0, &n, alternates);
        if (n)
        {
            *out = alternates[level >= 2 && n >= 2 ? 1 : 0];
            done = true;
        }
    }
    hb_set_destroy(lookups);
    return LITRYN_OK;
}

_Static_assert((int)LITRYN_MATH_KERN_TOP_RIGHT == (int)HB_OT_MATH_KERN_TOP_RIGHT &&
                   (int)LITRYN_MATH_KERN_TOP_LEFT == (int)HB_OT_MATH_KERN_TOP_LEFT &&
                   (int)LITRYN_MATH_KERN_BOTTOM_RIGHT == (int)HB_OT_MATH_KERN_BOTTOM_RIGHT &&
                   (int)LITRYN_MATH_KERN_BOTTOM_LEFT == (int)HB_OT_MATH_KERN_BOTTOM_LEFT,
               "maths kern corners are HarfBuzz's");

static litryn_result math_kern(void *user, litryn_u32 glyph, unsigned corner, int64_t height,
                               int64_t *out)
{
    if (corner > HB_OT_MATH_KERN_BOTTOM_LEFT || height < INT32_MIN || height > INT32_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out =
        hb_ot_math_get_glyph_kerning(user, glyph, (hb_ot_math_kern_t)corner, (hb_position_t)height);
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_math_face(void *user, litryn_typesetting_face face,
                                             litryn_math_face *out, bool *found)
{
    litryn_font_opentype *r = user;
    if (!r || !out || !found || !face.value || face.value > r->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = r->faces[face.value - 1].font;
    *found = hb_ot_math_has_data(hb_font_get_face(font));
    *out = (litryn_math_face){0};
    if (!*found)
    {
        return LITRYN_OK;
    }
    out->user = font;
    out->units_per_em = hb_face_get_upem(hb_font_get_face(font));
    for (int k = 0; k < LITRYN_MATH_CONSTANT_COUNT; ++k)
    {
        out->constants[k] = hb_ot_math_get_constant(font, (hb_ot_math_constant_t)k);
    }
    out->min_connector_overlap = hb_ot_math_get_min_connector_overlap(font, HB_DIRECTION_BTT);
    out->glyph = math_glyph;
    out->info = math_info;
    out->variants = math_variants;
    out->assembly = math_assembly;
    out->script_glyph = math_script_glyph;
    out->kern = math_kern;
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_with_math(litryn_allocator a, litryn_u64 identity,
                                             const litryn_font_opentype *base,
                                             litryn_font_resource math, litryn_font_opentype **out)
{
    if (!base || !out || base->count >= SIZE_MAX / sizeof(litryn_font_opentype_face) - 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 from = litryn_font_resources_namespace(base->resources);
    const size_t count = base->count + 1;
    litryn_font_opentype_face *faces = NULL;
    litryn_result s = litryn_allocate(a, count * sizeof(*faces),
                                      _Alignof(litryn_font_opentype_face), (void **)&faces);
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; s == LITRYN_OK && i < base->count; ++i)
    {
        litryn_font_resource resource;
        s = litryn_font_resources_get(base->resources, from, i + 1, &resource);
        faces[i] = (litryn_font_opentype_face){.family = base->faces[i].family,
                                               .family_length = base->faces[i].family_length,
                                               .weight = base->faces[i].weight,
                                               .style = base->faces[i].style,
                                               .file = {.bytes = resource.bytes,
                                                        .length = resource.length,
                                                        .face_index = resource.face_index}};
    }
    faces[base->count] =
        (litryn_font_opentype_face){.family = LITRYN_MATH_RELEASE_FAMILY,
                                    .family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
                                    .weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
                                    .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                                    .file = math};
    if (s == LITRYN_OK)
    {
        s = litryn_font_opentype_create_faces(
            a, identity, faces, count, (litryn_font_resource_limits){count, SIZE_MAX, SIZE_MAX},
            out);
    }
    litryn_deallocate(a, faces, count * sizeof(*faces), _Alignof(litryn_font_opentype_face));
    return s;
}
