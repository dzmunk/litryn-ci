#include "font_opentype_internal.h"
#include <hb-ot.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define TRY_FONT(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* A face's optical margin data (litryn_font_opentype_face_margins), read the first time asked. */
typedef struct margin_table
{
    litryn_typesetting_margin_glyph *glyphs;
    size_t count;
    bool read;
} margin_table;

typedef struct provided_face
{
    hb_font_t *font;
    margin_table margins; /* Its regular instance's, for a variable face. */
    char *family;
    size_t family_length;
    unsigned weight, width, style; /* As declared (litryn_font_opentype_face). */
    /* The weights and widths (thousandths) it provides: what it declares, else 400 and 100% for a
     * static face and the range of its axis for a variable one. */
    unsigned weight_low, weight_high, width_low, width_high;
    bool weight_axis, width_axis; /* A variable face's `wght` and `wdth` axes. */
    bool stands_in;               /* litryn_font_opentype_face.stands_in. */
    litryn_font_opentype_role role;
    const char *language; /* A collection's region (litryn_font_opentype_face), else NULL. */
} provided_face;

/* A variable face's instance, opened when first asked and kept while the provider lives, so a
 * shaping call's borrowed token outlives its intervening resolver calls. */
typedef struct instance_font
{
    litryn_u64 face;
    hb_font_t *font;
    margin_table margins;
} instance_font;

struct litryn_font_opentype
{
    litryn_allocator allocator;
    litryn_font_resources *resources;
    provided_face *faces;
    size_t count;
    instance_font *instances;
    size_t instance_count, instance_capacity;
};

static bool table(hb_face_t *face, hb_tag_t tag)
{
    hb_blob_t *b = hb_face_reference_table(face, tag);
    bool present = hb_blob_get_length(b) != 0;
    hb_blob_destroy(b);
    return present;
}

/* Whether the face has colour or bitmap glyphs, which are refused (LANGUAGE "Fonts"). */
static litryn_u32 big_u32(const unsigned char *p)
{
    return (litryn_u32)p[0] << 24 | (litryn_u32)p[1] << 16 | (litryn_u32)p[2] << 8 | p[3];
}

/* Whether the face's table directory reads and every table it lists lies within the file:
 * HarfBuzz clamps a table that runs past the end, so a file cut short would open and fail at
 * its first outline instead of being refused as no usable font. */
static bool tables_within(const unsigned char *bytes, size_t length, litryn_u32 index)
{
    size_t at = 0;
    if (length >= 12 && !memcmp(bytes, "ttcf", 4))
    {
        const litryn_u32 count = big_u32(bytes + 8);
        if (index >= count || (length - 12) / 4 <= index)
        {
            return false;
        }
        at = big_u32(bytes + 12 + 4 * (size_t)index);
    }
    else if (index)
    {
        return false;
    }
    if (at > length || length - at < 12)
    {
        return false;
    }
    const size_t tables = (size_t)bytes[at + 4] << 8 | bytes[at + 5];
    if ((length - at - 12) / 16 < tables)
    {
        return false;
    }
    for (size_t i = 0; i < tables; ++i)
    {
        const unsigned char *record = bytes + at + 12 + 16 * i;
        const litryn_u32 offset = big_u32(record + 8), size = big_u32(record + 12);
        if (offset > length || size > length - offset)
        {
            return false;
        }
    }
    return true;
}

static bool coloured(hb_face_t *face)
{
    return hb_ot_color_has_layers(face) || hb_ot_color_has_paint(face) ||
           hb_ot_color_has_svg(face) || hb_ot_color_has_png(face) ||
           table(face, HB_TAG('s', 'b', 'i', 'x')) || table(face, HB_TAG('E', 'B', 'D', 'T'));
}

/* Sets an instance's coordinates: `code`'s weight and width (litryn_font_face_value) on the axes
 * the face has, the regular instance (400, 100%) for code zero; false when HarfBuzz could not
 * keep them. */
static bool set_instance(hb_font_t *font, litryn_u32 code)
{
    hb_face_t *face = hb_font_get_face(font);
    hb_variation_t axes[2];
    unsigned count = 0;
    hb_ot_var_axis_info_t info;
    if (hb_ot_var_find_axis_info(face, HB_TAG('w', 'g', 'h', 't'), &info))
    {
        const unsigned weight = code & 1023u;
        axes[count++] =
            (hb_variation_t){HB_TAG('w', 'g', 'h', 't'), weight ? (float)weight : 400.f};
    }
    if (hb_ot_var_find_axis_info(face, HB_TAG('w', 'd', 't', 'h'), &info))
    {
        const unsigned width = code >> 10;
        axes[count++] =
            (hb_variation_t){HB_TAG('w', 'd', 't', 'h'), width ? (float)width / 10.f : 100.f};
    }
    hb_font_set_variations(font, axes, count);
    unsigned length = 0;
    (void)hb_font_get_var_coords_normalized(font, &length);
    return length == hb_ot_var_get_axis_count(face);
}

litryn_result litryn_font_opentype_refusal(const litryn_font_resource *r,
                                           litryn_font_opentype_reason *reason)
{
    *reason = LITRYN_FONT_OPENTYPE_UNUSABLE;
    hb_font_t *font = NULL;
    const litryn_result s = litryn_font_opentype_open(r, &font);
    if (s == LITRYN_OK)
    {
        *reason = LITRYN_FONT_OPENTYPE_USABLE;
        hb_font_destroy(font);
        return LITRYN_OK;
    }
    if (s != LITRYN_ERROR_INVALID_ARGUMENT || r->length > UINT_MAX)
    {
        return s;
    }
    hb_blob_t *blob = hb_blob_create_or_fail((const char *)r->bytes, (unsigned)r->length,
                                             HB_MEMORY_MODE_READONLY, NULL, NULL);
    if (!blob)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (r->face_index < hb_face_count(blob))
    {
        hb_face_t *face = hb_face_create(blob, r->face_index);
        *reason = coloured(face) ? LITRYN_FONT_OPENTYPE_COLOUR : *reason;
        hb_face_destroy(face);
    }
    hb_blob_destroy(blob);
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_open(const litryn_font_resource *r, hb_font_t **out)
{
    if (!r || !out || !r->bytes || !r->length || r->length > UINT_MAX || r->face_index > 65535 ||
        !tables_within(r->bytes, r->length, r->face_index))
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
    bool ok = upem && upem <= INT_MAX && glyphs && (!r->units_per_em || upem == r->units_per_em) &&
              (!r->glyph_count || glyphs == r->glyph_count) &&
              (table(face, HB_TAG('g', 'l', 'y', 'f')) || table(face, HB_TAG('C', 'F', 'F', ' ')) ||
               table(face, HB_TAG('C', 'F', 'F', '2'))) &&
              !coloured(face);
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
    /* A variable face opens at its regular instance, what instance code zero names. */
    if (hb_ot_var_has_data(hb_font_get_face(font)) && !set_instance(font, 0))
    {
        hb_font_destroy(font);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_font_make_immutable(font);
    *out = font;
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_instance(hb_font_t *base, litryn_u64 face, hb_font_t **out)
{
    const litryn_u32 code = litryn_font_face_instance(face);
    if (!base || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!code)
    {
        *out = base;
        return LITRYN_OK;
    }
    hb_face_t *shared = hb_font_get_face(base);
    if (!hb_ot_var_has_data(shared))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = hb_font_create(shared);
    if (font == hb_font_get_empty())
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_ot_font_set_funcs(font);
    const unsigned upem = hb_face_get_upem(shared);
    hb_font_set_scale(font, (int)upem, (int)upem);
    if (!set_instance(font, code))
    {
        hb_font_destroy(font);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_font_make_immutable(font);
    *out = font;
    return LITRYN_OK;
}

void litryn_font_opentype_release(hb_font_t *base, hb_font_t *font)
{
    if (font != base)
    {
        hb_font_destroy(font);
    }
}

/* The font of face value `face` in provider r, its instance opened once (instance_font). */
static litryn_result face_font(litryn_font_opentype *r, litryn_u64 face, hb_font_t **out)
{
    const litryn_u64 id = litryn_font_face_id(face);
    if (!r || !id || id > r->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *base = r->faces[id - 1].font;
    if (!litryn_font_face_instance(face))
    {
        *out = base;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < r->instance_count; ++i)
    {
        if (r->instances[i].face == face)
        {
            *out = r->instances[i].font;
            return LITRYN_OK;
        }
    }
    if (r->instance_count == r->instance_capacity)
    {
        const size_t grown = r->instance_capacity ? r->instance_capacity * 2 : 4;
        if (grown > SIZE_MAX / sizeof(instance_font))
        {
            return LITRYN_ERROR_LIMIT;
        }
        instance_font *next = NULL;
        litryn_result s = litryn_allocate(r->allocator, grown * sizeof(instance_font),
                                          _Alignof(instance_font), (void **)&next);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (r->instance_count)
        {
            memcpy(next, r->instances, r->instance_count * sizeof(instance_font));
            litryn_deallocate(r->allocator, r->instances,
                              r->instance_capacity * sizeof(instance_font),
                              _Alignof(instance_font));
        }
        r->instances = next;
        r->instance_capacity = grown;
    }
    hb_font_t *font = NULL;
    const litryn_result s = litryn_font_opentype_instance(base, face, &font);
    if (s != LITRYN_OK)
    {
        return s;
    }
    r->instances[r->instance_count++] = (instance_font){.face = face, .font = font};
    *out = font;
    return LITRYN_OK;
}

static void release_margins(litryn_allocator a, margin_table *t)
{
    if (t->count)
    {
        litryn_deallocate(a, t->glyphs, t->count * sizeof(*t->glyphs),
                          _Alignof(litryn_typesetting_margin_glyph));
    }
    *t = (margin_table){0};
}

void litryn_font_opentype_destroy(litryn_font_opentype *r)
{
    if (!r)
    {
        return;
    }
    for (size_t i = 0; i < r->instance_count; ++i)
    {
        hb_font_destroy(r->instances[i].font);
        release_margins(r->allocator, &r->instances[i].margins);
    }
    if (r->instances)
    {
        litryn_deallocate(r->allocator, r->instances, r->instance_capacity * sizeof(instance_font),
                          _Alignof(instance_font));
    }
    for (size_t i = 0; r->faces && i < r->count; ++i)
    {
        hb_font_destroy(r->faces[i].font);
        release_margins(r->allocator, &r->faces[i].margins);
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

/* A variable face's axes (LANGUAGE "Fonts"): an axis it has provides the whole numbers its range
 * covers where the declaration writes no value, and a written value must lie in it; a face without
 * the axis provides what it declares. */
static litryn_result provided_axes(provided_face *f, hb_face_t *face)
{
    hb_ot_var_axis_info_t info;
    f->weight_axis = hb_ot_var_find_axis_info(face, HB_TAG('w', 'g', 'h', 't'), &info);
    if (f->weight_axis)
    {
        const double low = info.min_value < 1.f ? 1.0 : ceil((double)info.min_value);
        const double high = info.max_value > 1000.f ? 1000.0 : floor((double)info.max_value);
        if (low > high || (f->weight && (f->weight < low || f->weight > high)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->weight_low = f->weight ? f->weight : (unsigned)low;
        f->weight_high = f->weight ? f->weight : (unsigned)high;
    }
    f->width_axis = hb_ot_var_find_axis_info(face, HB_TAG('w', 'd', 't', 'h'), &info);
    if (f->width_axis)
    {
        /* Thousandths of the normal width: the axis is in percent. */
        const double low = info.min_value < 1.f ? 10.0 : ceil((double)info.min_value * 10.0);
        const double high =
            info.max_value > 1000.f ? 10000.0 : floor((double)info.max_value * 10.0);
        if (low > high || (f->width && (f->width < low || f->width > high)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->width_low = f->width ? f->width : (unsigned)low;
        f->width_high = f->width ? f->width : (unsigned)high;
    }
    return LITRYN_OK;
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
        if (!faces[i].family || !faces[i].family_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (faces[i].family_length > SIZE_MAX - names)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        names += faces[i].family_length;
        bool shared = false;
        for (size_t k = 0; k < i && !shared; ++k)
        {
            shared = faces[k].file.bytes == faces[i].file.bytes &&
                     faces[k].file.length == faces[i].file.length;
        }
        if (shared)
        {
            continue;
        }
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
    /* Each face's descriptor, sized to the faces (DEVELOPMENT "No artificial limits"). */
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
            r->faces[i].role = faces[i].role;
            r->faces[i].stands_in = faces[i].stands_in;
            r->faces[i].language = faces[i].language;
            r->faces[i].weight = faces[i].weight;
            r->faces[i].width = faces[i].width;
            r->faces[i].style = faces[i].style;
            r->faces[i].weight_low = r->faces[i].weight_high =
                faces[i].weight ? faces[i].weight : 400u;
            r->faces[i].width_low = r->faces[i].width_high =
                faces[i].width ? faces[i].width : (unsigned)LITRYN_TYPOGRAPHY_WIDTH_UNIT;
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
            s = provided_axes(&r->faces[i], hb_font_get_face(font));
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
            .family = family,
            .family_length = length,
            .weight = i & 1 ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
            .style = i & 2 ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
            .file = files[i]};
    }
    return litryn_font_opentype_create_faces(a, identity, faces, 4, limits, out);
}

litryn_font_resources *litryn_font_opentype_resources(const litryn_font_opentype *r)
{
    return r ? r->resources : NULL;
}

/* The scalar the face is asked for: a tab is set as a space whose advance its line decides
 * (LANGUAGE §4), capitals as their capital. */
static litryn_u32 asked_scalar(const litryn_typesetting_font_request *q, size_t i)
{
    const litryn_u32 scalar =
        q->domain == LITRYN_TYPESETTING_DISPLAY ? q->display_scalars[i].value : q->scalars[i].value;
    return scalar == '\t'                         ? ' '
           : litryn_typesetting_capitals(&q->key) ? litryn_typesetting_capital(scalar)
                                                  : scalar;
}

/* Whether face i holds every character of the cluster. */
static bool holds(const litryn_font_opentype *r, size_t i, const litryn_typesetting_font_request *q)
{
    for (size_t k = 0; k < q->scalar_count; ++k)
    {
        hb_codepoint_t glyph;
        if (!hb_font_get_nominal_glyph(r->faces[i].font, asked_scalar(q, k), &glyph))
        {
            return false;
        }
    }
    return true;
}

static bool named(const provided_face *f, const char *family, size_t length)
{
    return f->family_length == length && !memcmp(f->family, family, length);
}

/* The script with no italic or oblique tradition whose italic text a family without an italic
 * face sets upright (LANGUAGE "Selection"). */
static bool upright_script(hb_script_t script)
{
    static const hb_script_t upright[] = {
        HB_SCRIPT_ARABIC,   HB_SCRIPT_SYRIAC,   HB_SCRIPT_THAANA,     HB_SCRIPT_NKO,
        HB_SCRIPT_HEBREW,   HB_SCRIPT_ETHIOPIC, HB_SCRIPT_DEVANAGARI, HB_SCRIPT_BENGALI,
        HB_SCRIPT_GURMUKHI, HB_SCRIPT_GUJARATI, HB_SCRIPT_ORIYA,      HB_SCRIPT_TAMIL,
        HB_SCRIPT_TELUGU,   HB_SCRIPT_KANNADA,  HB_SCRIPT_MALAYALAM,  HB_SCRIPT_SINHALA,
        HB_SCRIPT_THAI,     HB_SCRIPT_LAO,      HB_SCRIPT_KHMER,      HB_SCRIPT_MYANMAR,
        HB_SCRIPT_TIBETAN,  HB_SCRIPT_JAVANESE, HB_SCRIPT_MONGOLIAN,  HB_SCRIPT_HAN,
        HB_SCRIPT_HIRAGANA, HB_SCRIPT_KATAKANA, HB_SCRIPT_HANGUL,     HB_SCRIPT_BOPOMOFO,
        HB_SCRIPT_YI};
    for (size_t i = 0; i < sizeof(upright) / sizeof(upright[0]); ++i)
    {
        if (script == upright[i])
        {
            return true;
        }
    }
    return false;
}

/* The cluster's script: its first character's that is neither Common nor Inherited, else its
 * run's (itemization), else Common. *common: all its characters are Common or Inherited; *han:
 * one is Han. */
static hb_script_t cluster_script(const litryn_typesetting_font_request *q, bool *common, bool *han)
{
    hb_unicode_funcs_t *unicode = hb_unicode_funcs_get_default();
    hb_script_t found = HB_SCRIPT_COMMON;
    *common = true;
    *han = false;
    for (size_t k = 0; k < q->scalar_count; ++k)
    {
        const hb_script_t script = hb_unicode_script(unicode, asked_scalar(q, k));
        *han = *han || script == HB_SCRIPT_HAN;
        if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED && *common)
        {
            found = script;
            *common = false;
        }
    }
    if (*common && q->domain == LITRYN_TYPESETTING_ITEMIZATION && q->scalar_count)
    {
        const unsigned char *t = q->scalars[0].script.tag;
        found = hb_script_from_iso15924_tag(HB_TAG(t[0], t[1], t[2], t[3]));
    }
    return found;
}

/* The region of a collection's faces the text's language asks for (`ja`, `ko`, `zh-hans`,
 * `zh-hant` or `zh-hk`); NULL when it names none (LANGUAGE "Selection"). */
static const char *region(const char *language, size_t length)
{
    char primary[4] = {0};
    size_t at = 0;
    while (at < length && language[at] != '-' && at < 3)
    {
        primary[at] = language[at];
        ++at;
    }
    if (at < length && language[at] != '-')
    {
        return NULL;
    }
    if (!strcmp(primary, "ja") || !strcmp(primary, "ko"))
    {
        return !strcmp(primary, "ja") ? "ja" : "ko";
    }
    if (strcmp(primary, "zh"))
    {
        return NULL;
    }
    bool hans = false, hant = false, traditional = false, hong_kong = false;
    while (at < length)
    {
        const size_t from = ++at;
        while (at < length && language[at] != '-')
        {
            ++at;
        }
        const size_t n = at - from;
        const char *t = language + from;
        hans = hans || (n == 4 && !memcmp(t, "hans", 4));
        hant = hant || (n == 4 && !memcmp(t, "hant", 4));
        traditional = traditional || (n == 2 && (!memcmp(t, "tw", 2) || !memcmp(t, "mo", 2)));
        hong_kong = hong_kong || (n == 2 && !memcmp(t, "hk", 2));
    }
    return hans ? "zh-hans" : hong_kong ? "zh-hk" : hant || traditional ? "zh-hant" : "zh-hans";
}

/* The face of family `family` (provider faces from `first`) for the key's weight, width and
 * `style`, in a collection its region `place`: one declaring exactly that weight and width, else
 * the first whose ranges cover them; r->count for none. */
static size_t exact_face(const litryn_font_opentype *r, const char *family, size_t length,
                         unsigned weight, unsigned width, unsigned style, const char *place)
{
    for (size_t pass = 0; pass < 2; ++pass)
    {
        for (size_t i = 0; i < r->count; ++i)
        {
            const provided_face *f = &r->faces[i];
            const bool point = f->weight_low == f->weight_high && f->width_low == f->width_high;
            if ((pass || point) && named(f, family, length) && style == f->style &&
                weight >= f->weight_low && weight <= f->weight_high && width >= f->width_low &&
                width <= f->width_high && (!f->language || !place || !strcmp(f->language, place)))
            {
                return i;
            }
        }
    }
    return r->count;
}

/* Whether some face of the family holds the cluster; *any whether the family has a face. */
static bool family_holds(const litryn_font_opentype *r, const char *family, size_t length,
                         const litryn_typesetting_font_request *q, bool *any)
{
    *any = false;
    for (size_t i = 0; i < r->count; ++i)
    {
        if (named(&r->faces[i], family, length))
        {
            *any = true;
            if (holds(r, i, q))
            {
                return true;
            }
        }
    }
    return false;
}

litryn_result litryn_font_opentype_resolve(void *user, const litryn_typesetting_font_request *q,
                                           litryn_typesetting_font *out)
{
    litryn_font_opentype *r = user;
    if (!r || !q || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_typesetting_font){0};
    const unsigned weight = litryn_typography_weight_number(q->key.weight);
    const unsigned width = litryn_typography_width_thousandths(q->key.width);
    const char *list = q->family;
    const size_t list_length = q->key.family.length;
    /* Every listed family must have a face: a name the document lacks is its `missing font`. */
    const char *chosen = NULL;
    size_t chosen_length = 0, after = list_length + 1;
    bool stands_in = false, first = true;
    for (size_t at = 0; at <= list_length;)
    {
        const char *end = memchr(list + at, LITRYN_FONT_FAMILY_SEPARATOR, list_length - at);
        const size_t length = end ? (size_t)(end - (list + at)) : list_length - at;
        bool any = false;
        bool held = false;
        if (chosen)
        {
            for (size_t i = 0; i < r->count && !any; ++i)
            {
                any = named(&r->faces[i], list + at, length);
            }
        }
        else
        {
            held = family_holds(r, list + at, length, q, &any);
        }
        if (!any)
        {
            return LITRYN_OK;
        }
        if (held)
        {
            chosen = list + at;
            chosen_length = length;
            after = at + length + 1;
            stands_in = !first;
        }
        first = false;
        at += length + 1;
    }
    bool common, han;
    const hb_script_t script = cluster_script(q, &common, &han);
    /* A cluster of Common and Inherited characters stays in the family before it. */
    /* A face id is 24 bits (font_resources.h), so it fits a size_t. */
    const size_t preferred = (size_t)litryn_font_face_id(q->prefer.value);
    if (common && preferred && preferred <= r->count && holds(r, preferred - 1, q))
    {
        chosen = r->faces[preferred - 1].family;
        chosen_length = r->faces[preferred - 1].family_length;
        stands_in = (q->prefer.value & LITRYN_TYPESETTING_FACE_STANDS_IN) != 0;
        after = list_length + 1;
    }
    /* After the list, the release fallback's first family with a face holding it. */
    for (size_t i = 0; !chosen && i < r->count; ++i)
    {
        if (r->faces[i].role == LITRYN_FONT_OPENTYPE_FALLBACK && holds(r, i, q))
        {
            chosen = r->faces[i].family;
            chosen_length = r->faces[i].family_length;
            stands_in = true;
        }
    }
    if (!chosen)
    {
        return LITRYN_OK;
    }
    const char *place = region(q->language, q->key.language.length);
    size_t index = exact_face(r, chosen, chosen_length, weight, width, q->key.style,
                              place ? place : "zh-hans");
    if (index == r->count && q->key.style == LITRYN_TYPOGRAPHY_ITALIC && upright_script(script))
    {
        index = exact_face(r, chosen, chosen_length, weight, width, LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                           place ? place : "zh-hans");
    }
    if (index == r->count || !holds(r, index, q))
    {
        return LITRYN_OK;
    }
    /* A face standing in yields to the next listed family whose own face is usable. */
    for (size_t at = after; r->faces[index].stands_in && at <= list_length;)
    {
        const char *end = memchr(list + at, LITRYN_FONT_FAMILY_SEPARATOR, list_length - at);
        const size_t length = end ? (size_t)(end - (list + at)) : list_length - at;
        size_t next = exact_face(r, list + at, length, weight, width, q->key.style,
                                 place ? place : "zh-hans");
        if (next == r->count && q->key.style == LITRYN_TYPOGRAPHY_ITALIC && upright_script(script))
        {
            next = exact_face(r, list + at, length, weight, width, LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                              place ? place : "zh-hans");
        }
        if (next != r->count && !r->faces[next].stands_in && holds(r, next, q))
        {
            index = next;
            stands_in = true;
        }
        at += length + 1;
    }
    /* A variable face's instance: the coordinates asked on the axes it has (font_resources.h). */
    const provided_face *f = &r->faces[index];
    const litryn_u64 face =
        litryn_font_face_value(index + 1, f->weight_axis ? q->key.weight : 0u,
                               f->width_axis ? q->key.width : 0u) |
        (stands_in ? LITRYN_TYPESETTING_FACE_STANDS_IN : 0u) |
        (f->language && !place && han ? LITRYN_TYPESETTING_FACE_REGION_DEFAULT : 0u);
    hb_font_t *font = NULL;
    TRY_FONT(face_font(r, face, &font));
    *out = (litryn_typesetting_font){.found = true, .face = {face}, .token = font};
    return LITRYN_OK;
}

int litryn_font_opentype_family_holds(const litryn_font_opentype *r, const char *family,
                                      size_t length, litryn_u32 scalar)
{
    int held = -1;
    for (size_t i = 0; r && i < r->count && held != 1; ++i)
    {
        hb_codepoint_t glyph;
        if (r->faces[i].role == LITRYN_FONT_OPENTYPE_TEXT && named(&r->faces[i], family, length))
        {
            held = hb_font_get_nominal_glyph(r->faces[i].font, scalar, &glyph) ? 1 : 0;
        }
    }
    return held;
}

bool litryn_font_opentype_common(litryn_u32 scalar)
{
    const hb_script_t script = hb_unicode_script(hb_unicode_funcs_get_default(), scalar);
    return script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED;
}

litryn_result litryn_font_opentype_metrics(void *user,
                                           const litryn_line_geometry_font_metrics_request *q,
                                           litryn_line_geometry_font_metrics *out)
{
    litryn_font_opentype *r = user;
    hb_font_t *font = NULL;
    if (!r || !q || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_FONT(face_font(r, q->face.value, &font));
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
    hb_font_t *font = NULL;
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_FONT(face_font(r, face.value, &font));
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

/* A glyph's bound, zero where no lookup covers it. */
static int64_t margin_bound(const hb_map_t *bounds, hb_codepoint_t glyph)
{
    return hb_map_has(bounds, glyph) ? (int32_t)(litryn_u32)hb_map_get(bounds, glyph) : 0;
}

/* Each glyph's sum of what the lookups of one margin feature set it by: HarfBuzz's optical bound
 * (hb_ot_layout_lookup_get_optical_bound), negative for a glyph standing out past the margin, at
 * the font's instance. */
static litryn_result margin_bounds(hb_font_t *font, hb_tag_t feature, hb_direction_t direction,
                                   hb_map_t *bounds)
{
    hb_face_t *face = hb_font_get_face(font);
    const hb_tag_t features[] = {feature, HB_TAG_NONE};
    hb_set_t *lookups = hb_set_create();
    hb_set_t *glyphs = hb_set_create();
    hb_ot_layout_collect_lookups(face, HB_OT_TAG_GPOS, NULL, NULL, features, lookups);
    litryn_result s = hb_set_allocation_successful(lookups) && hb_set_allocation_successful(glyphs)
                          ? LITRYN_OK
                          : LITRYN_ERROR_OUT_OF_MEMORY;
    for (hb_codepoint_t lookup = HB_SET_VALUE_INVALID;
         s == LITRYN_OK && hb_set_next(lookups, &lookup);)
    {
        hb_set_clear(glyphs);
        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GPOS, lookup, NULL, glyphs, NULL, NULL);
        if (!hb_set_allocation_successful(glyphs))
        {
            s = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        for (hb_codepoint_t glyph = HB_SET_VALUE_INVALID;
             s == LITRYN_OK && hb_set_next(glyphs, &glyph);)
        {
            const int64_t sum = margin_bound(bounds, glyph) + hb_ot_layout_lookup_get_optical_bound(
                                                                  font, lookup, direction, glyph);
            const int32_t clamped = sum < INT32_MIN   ? INT32_MIN
                                    : sum > INT32_MAX ? INT32_MAX
                                                      : (int32_t)sum;
            hb_map_set(bounds, glyph, (hb_codepoint_t)(litryn_u32)clamped);
            if (!hb_map_allocation_successful(bounds))
            {
                s = LITRYN_ERROR_OUT_OF_MEMORY;
            }
        }
    }
    hb_set_destroy(glyphs);
    hb_set_destroy(lookups);
    return s;
}

/* The hang a bound sets: how far past the margin it stands, nothing for a glyph set inward. */
static litryn_u32 margin_hang(const hb_map_t *bounds, hb_codepoint_t glyph)
{
    const int64_t bound = margin_bound(bounds, glyph);
    return bound < 0 ? (litryn_u32)-bound : 0;
}

/* A face's `lfbd` and `rtbd` (TEXT_COMPOSITION "Optical margin alignment"), every script's and
 * language's lookups of each applied in order to each glyph they cover, as shaping with the feature
 * would; a face with neither feature reads nothing more. */
static litryn_result read_margins(litryn_allocator a, hb_font_t *font, margin_table *out)
{
    hb_face_t *face = hb_font_get_face(font);
    if (!hb_ot_layout_has_positioning(face))
    {
        out->read = true;
        return LITRYN_OK;
    }
    hb_map_t *bounds[2] = {hb_map_create(), hb_map_create()};
    hb_set_t *listed = hb_set_create();
    litryn_result s = hb_map_allocation_successful(bounds[0]) &&
                              hb_map_allocation_successful(bounds[1]) &&
                              hb_set_allocation_successful(listed)
                          ? LITRYN_OK
                          : LITRYN_ERROR_OUT_OF_MEMORY;
    if (s == LITRYN_OK)
    {
        s = margin_bounds(font, HB_TAG('l', 'f', 'b', 'd'), HB_DIRECTION_LTR, bounds[0]);
    }
    if (s == LITRYN_OK)
    {
        s = margin_bounds(font, HB_TAG('r', 't', 'b', 'd'), HB_DIRECTION_RTL, bounds[1]);
    }
    for (size_t k = 0; s == LITRYN_OK && k < 2; ++k)
    {
        hb_map_keys(bounds[k], listed);
    }
    const size_t count = s == LITRYN_OK ? hb_set_get_population(listed) : 0;
    if (s == LITRYN_OK && !hb_set_allocation_successful(listed))
    {
        s = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_typesetting_margin_glyph *glyphs = NULL;
    if (s == LITRYN_OK && count)
    {
        s = count > SIZE_MAX / sizeof(*glyphs)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(a, count * sizeof(*glyphs),
                                  _Alignof(litryn_typesetting_margin_glyph), (void **)&glyphs);
    }
    size_t at = 0;
    for (hb_codepoint_t glyph = HB_SET_VALUE_INVALID;
         s == LITRYN_OK && at < count && hb_set_next(listed, &glyph); ++at)
    {
        glyphs[at] = (litryn_typesetting_margin_glyph){
            .glyph = glyph,
            .left = margin_hang(bounds[0], glyph),
            .right = margin_hang(bounds[1], glyph),
            .listed = (hb_map_has(bounds[0], glyph) ? LITRYN_TYPESETTING_MARGIN_LEFT : 0u) |
                      (hb_map_has(bounds[1], glyph) ? LITRYN_TYPESETTING_MARGIN_RIGHT : 0u)};
    }
    hb_set_destroy(listed);
    hb_map_destroy(bounds[1]);
    hb_map_destroy(bounds[0]);
    if (s != LITRYN_OK)
    {
        if (glyphs)
        {
            litryn_deallocate(a, glyphs, count * sizeof(*glyphs),
                              _Alignof(litryn_typesetting_margin_glyph));
        }
        return s;
    }
    *out = (margin_table){.glyphs = glyphs, .count = count, .read = true};
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_face_margins(void *user, litryn_typesetting_face face,
                                                const litryn_typesetting_margin_glyph **out,
                                                size_t *count)
{
    litryn_font_opentype *r = user;
    hb_font_t *font = NULL;
    if (!r || !out || !count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_FONT(face_font(r, face.value, &font));
    margin_table *table = &r->faces[litryn_font_face_id(face.value) - 1].margins;
    for (size_t i = 0; litryn_font_face_instance(face.value) && i < r->instance_count; ++i)
    {
        table = r->instances[i].face == face.value ? &r->instances[i].margins : table;
    }
    if (!table->read)
    {
        TRY_FONT(read_margins(r->allocator, font, table));
    }
    *out = table->glyphs;
    *count = table->count;
    return LITRYN_OK;
}

litryn_result litryn_font_opentype_face_lines(void *user, litryn_typesetting_face face,
                                              int64_t out[5])
{
    litryn_font_opentype *r = user;
    hb_font_t *font = NULL;
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_FONT(face_font(r, face.value, &font));
    static const hb_ot_metrics_tag_t tags[5] = {
        HB_OT_METRICS_TAG_UNDERLINE_OFFSET, HB_OT_METRICS_TAG_UNDERLINE_SIZE,
        HB_OT_METRICS_TAG_STRIKEOUT_OFFSET, HB_OT_METRICS_TAG_STRIKEOUT_SIZE,
        HB_OT_METRICS_TAG_HORIZONTAL_ASCENDER};
    for (size_t k = 0; k < 5; ++k)
    {
        hb_position_t v = 0;
        hb_ot_metrics_get_position_with_fallback(font, tags[k], &v);
        out[k] = v;
    }
    return out[1] > 0 && out[3] > 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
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
    if (!r || !out_feature || (!utf8 && length) || length > INT_MAX ||
        (position != LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT &&
         position != LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT &&
         position != LITRYN_TYPESETTING_GLYPHS_SMCP && position != LITRYN_TYPESETTING_GLYPHS_C2SC))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *font = NULL;
    TRY_FONT(face_font(r, face.value, &font));
    *out_feature = LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    bool all = false;
    if (position == LITRYN_TYPESETTING_GLYPHS_SMCP || position == LITRYN_TYPESETTING_GLYPHS_C2SC)
    {
        const bool lower = position == LITRYN_TYPESETTING_GLYPHS_SMCP;
        litryn_result status =
            covers(font, lower ? HB_TAG('s', 'm', 'c', 'p') : HB_TAG('c', '2', 's', 'c'), utf8,
                   length, &all);
        *out_feature = status == LITRYN_OK && all
                           ? lower ? LITRYN_TYPOGRAPHY_FEATURE_SMCP : LITRYN_TYPOGRAPHY_FEATURE_C2SC
                           : *out_feature;
        return status;
    }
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
    hb_font_t *font = NULL;
    if (!r || !out || !found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_FONT(face_font(r, face.value, &font));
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

litryn_result litryn_font_opentype_nearest_file(const litryn_font_opentype *provider,
                                                unsigned weight, bool italic,
                                                litryn_font_resource *out)
{
    if (!provider || !provider->count || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned slant = italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE;
    bool own_slant = false;
    for (size_t i = 0; i < provider->count && !own_slant; ++i)
    {
        own_slant = provider->faces[i].style == slant;
    }
    size_t best = SIZE_MAX;
    unsigned best_distance = 0;
    for (size_t i = 0; i < provider->count; ++i)
    {
        const provided_face *f = provider->faces + i;
        if (own_slant && f->style != slant)
        {
            continue;
        }
        /* The weight it provides closest to the one asked: within its range, none. */
        const unsigned distance = weight < f->weight_low    ? f->weight_low - weight
                                  : weight > f->weight_high ? weight - f->weight_high
                                                            : 0;
        const bool lighter = best != SIZE_MAX && distance == best_distance &&
                             f->weight_low < provider->faces[best].weight_low;
        if (best == SIZE_MAX || distance < best_distance || lighter)
        {
            best = i;
            best_distance = distance;
        }
    }
    return litryn_font_resources_get(
        provider->resources, litryn_font_resources_namespace(provider->resources), best + 1, out);
}

litryn_result litryn_font_opentype_with_faces(litryn_allocator a, litryn_u64 identity,
                                              const litryn_font_opentype *base,
                                              const litryn_font_opentype_face *more,
                                              size_t more_count, litryn_font_opentype **out)
{
    if (!base || !out || (more_count && !more) ||
        base->count > SIZE_MAX / sizeof(litryn_font_opentype_face) - more_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 from = litryn_font_resources_namespace(base->resources);
    const size_t count = base->count + more_count;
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
                                               .width = base->faces[i].width,
                                               .style = base->faces[i].style,
                                               .role = base->faces[i].role,
                                               .language = base->faces[i].language,
                                               .stands_in = base->faces[i].stands_in,
                                               .file = {.bytes = resource.bytes,
                                                        .length = resource.length,
                                                        .face_index = resource.face_index}};
    }
    if (more_count)
    {
        memcpy(faces + base->count, more, more_count * sizeof(*faces));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_font_opentype_create_faces(
            a, identity, faces, count, (litryn_font_resource_limits){count, SIZE_MAX, SIZE_MAX},
            out);
    }
    litryn_deallocate(a, faces, count * sizeof(*faces), _Alignof(litryn_font_opentype_face));
    return s;
}
