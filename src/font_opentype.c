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
    hb_font_t *font;      /* NULL for a declared face whose file cannot be used. */
    margin_table margins; /* Its regular instance's, for a variable face. */
    char *family;
    size_t family_length;
    unsigned weight, width, style; /* As declared (litryn_font_opentype_face). */
    /* The weights and widths (thousandths) it provides: what it declares, else 400 and 100% for a
     * static face and the range of its axis for a variable one. */
    unsigned weight_low, weight_high, width_low, width_high;
    bool weight_axis, width_axis; /* A variable face's `wght` and `wdth` axes. */
    litryn_font_opentype_role role;
    /* The first face of its family, the faces of one name and role, by index; on that first face,
     * whether any of them has a file. */
    size_t family_first;
    bool usable;
    const char *language; /* A collection's region (litryn_font_opentype_face), else NULL. */
} provided_face;

/* A variable face's instance, opened when first asked and kept while the provider lives, so a
 * shaping call's borrowed token outlives its intervening resolver calls. */
typedef struct instance_font
{
    litryn_u64 face; /* litryn_font_face_outlines. */
    hb_font_t *font;
    margin_table margins;
} instance_font;

/* What a text asks of its fonts, and what follows from that alone. A family is given by its first
 * face, the provider's count for none. */
typedef struct asked_face
{
    unsigned weight, width, style;
    const char *place; /* The region taken in a collection, */
    bool placed;       /* and whether the text's language names it. */
    size_t own;        /* The first family of its list there is, else the default family. */
    bool unknown;      /* The list names a family there is not. */
    size_t nearest;    /* The face of `own` nearest the one asked, */
    litryn_u64 value;  /* and its value for all it holds, 0 where a cluster's script decides. */
} asked_face;

struct litryn_font_opentype
{
    litryn_allocator allocator;
    litryn_font_resources *resources;
    provided_face *faces;
    size_t count;
    /* The family of text whose list names none there is, by its first face: the default one, else
     * the first for text; count for none. */
    size_t default_family;
    instance_font *instances;
    size_t instance_count, instance_capacity;
    /* The last request's, for the next, which mostly asks the same (ask), with the list's and the
     * language's bytes. No weight is asked before the first. */
    asked_face asked;
    litryn_vector asked_list, asked_language;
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
        const litryn_u32 offset = big_u32(record + 8);
        const litryn_u32 size = big_u32(record + 12);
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
        if (r->instances[i].face == litryn_font_face_outlines(face))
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
    r->instances[r->instance_count++] =
        (instance_font){.face = litryn_font_face_outlines(face), .font = font};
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
    litryn_vector_destroy(&r->asked_list);
    litryn_vector_destroy(&r->asked_language);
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

static bool same_family(const provided_face *a, const provided_face *b)
{
    return a->role == b->role && a->family_length == b->family_length &&
           !memcmp(a->family, b->family, a->family_length);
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
    size_t held = count; /* The first face with a file. */
    for (size_t i = 0; i < count; ++i)
    {
        held = held == count && faces[i].file.bytes ? i : held;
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
    if (held == count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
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
    s = litryn_vector_init(&r->asked_list, a, 1, 1);
    s = s == LITRYN_OK ? litryn_vector_init(&r->asked_language, a, 1, 1) : s;
    s = s == LITRYN_OK
            ? litryn_allocate(a, count * sizeof(provided_face), _Alignof(provided_face), &table)
            : s;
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
            r->faces[i].language = faces[i].language;
            r->faces[i].weight = faces[i].weight;
            r->faces[i].width = faces[i].width;
            r->faces[i].style = faces[i].style;
            r->faces[i].weight_low = r->faces[i].weight_high =
                faces[i].weight ? faces[i].weight : 400u;
            r->faces[i].width_low = r->faces[i].width_high =
                faces[i].width ? faces[i].width : (unsigned)LITRYN_TYPOGRAPHY_WIDTH_UNIT;
        }
        if (s == LITRYN_OK)
        {
            size_t first = 0;
            while (first < i && !same_family(&r->faces[first], &r->faces[i]))
            {
                ++first;
            }
            r->faces[i].family_first = first;
            r->faces[first].usable |= faces[i].file.bytes != NULL;
        }
        /* A face without a file keeps its ID, naming the first file there is; nothing is set in
         * it. */
        const litryn_font_resource *file = &faces[faces[i].file.bytes ? i : held].file;
        hb_font_t *font = NULL;
        if (s == LITRYN_OK)
        {
            s = litryn_font_opentype_open(file, &font);
        }
        if (s == LITRYN_OK)
        {
            descriptors[i] = *file;
            descriptors[i].number = faces[i].file.number;
            descriptors[i].units_per_em = hb_face_get_upem(hb_font_get_face(font));
            descriptors[i].glyph_count = hb_face_get_glyph_count(hb_font_get_face(font));
            s = file == &faces[i].file ? provided_axes(&r->faces[i], hb_font_get_face(font)) : s;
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
        if (s == LITRYN_OK && faces[i].file.bytes)
        {
            s = litryn_font_opentype_open(&resource, &r->faces[i].font);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_font_opentype_destroy(r);
        return s;
    }
    r->default_family = count;
    for (size_t i = count; i-- > 0;)
    {
        const provided_face *f = &r->faces[i];
        const litryn_font_opentype_role best = r->default_family < count
                                                   ? r->faces[r->default_family].role
                                                   : LITRYN_FONT_OPENTYPE_FALLBACK;
        if (f->font &&
            (f->role == LITRYN_FONT_OPENTYPE_DEFAULT ||
             (f->role == LITRYN_FONT_OPENTYPE_TEXT && best != LITRYN_FONT_OPENTYPE_DEFAULT)))
        {
            r->default_family = f->family_first;
        }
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
            .file = files[i],
            .role = LITRYN_FONT_OPENTYPE_DEFAULT};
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

/* The ranges HarfBuzz hides, whether the face has a glyph or not. */
bool litryn_font_opentype_shows_nothing(litryn_u32 scalar)
{
    static const litryn_u32 ranges[][2] = {
        {0xad, 0xad},     {0x34f, 0x34f},     {0x61c, 0x61c},    {0x17b4, 0x17b5}, {0x180b, 0x180f},
        {0x200b, 0x200f}, {0x202a, 0x202e},   {0x2060, 0x206f},  {0xfe00, 0xfe0f}, {0xfeff, 0xfeff},
        {0xfff0, 0xfff8}, {0x1d173, 0x1d17a}, {0xe0000, 0xe0fff}};
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]) && ranges[i][0] <= scalar; ++i)
    {
        if (scalar <= ranges[i][1])
        {
            return true;
        }
    }
    return false;
}

/* Whether the face sets a character: with a glyph, or as nothing where it shows nothing. */
static bool sets(const provided_face *f, litryn_u32 scalar)
{
    hb_codepoint_t glyph;
    return hb_font_get_nominal_glyph(f->font, scalar, &glyph) ||
           litryn_font_opentype_shows_nothing(scalar);
}

/* Whether face i holds every character of the cluster. */
static bool holds(const litryn_font_opentype *r, size_t i, const litryn_typesetting_font_request *q)
{
    for (size_t k = 0; k < q->scalar_count; ++k)
    {
        if (!sets(&r->faces[i], asked_scalar(q, k)))
        {
            return false;
        }
    }
    return true;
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

/* The first family of this name, by its first face (a document's before the release's); r->count
 * for none. */
static size_t family_named(const litryn_font_opentype *r, const char *family, size_t length)
{
    for (size_t i = 0; i < r->count; ++i)
    {
        if (r->faces[i].family_length == length && !memcmp(r->faces[i].family, family, length))
        {
            return r->faces[i].family_first;
        }
    }
    return r->count;
}

static unsigned nearest_in(unsigned value, unsigned low, unsigned high)
{
    return value < low ? low : value > high ? high : value;
}

/* How far a value is from the one asked, zero for that one: of two as near, the one further from
 * normal counts as nearer (above, for normal itself). */
static unsigned apart(unsigned asked, unsigned provided, unsigned normal)
{
    if (asked == provided)
    {
        return 0;
    }
    const bool above = provided > asked;
    return 2 * (above ? provided - asked : asked - provided) + (above != (asked >= normal));
}

/* How far a face is from the one asked, in the order it counts (LANGUAGE "Selection"): another
 * region's of a collection, the other slant, the nearest width it provides, then the nearest
 * weight. All zero for the face asked. */
enum
{
    FACE_REGION,
    FACE_SLANT,
    FACE_WIDTH,
    FACE_WEIGHT,
    FACE_MEASURES
};

typedef struct face_distance
{
    unsigned by[FACE_MEASURES];
} face_distance;

static face_distance distance(const provided_face *f, const asked_face *a)
{
    return (face_distance){
        {[FACE_REGION] = f->language && strcmp(f->language, a->place),
         [FACE_SLANT] = f->style != a->style,
         [FACE_WIDTH] = apart(a->width, nearest_in(a->width, f->width_low, f->width_high),
                              LITRYN_TYPOGRAPHY_WIDTH_UNIT),
         [FACE_WEIGHT] =
             apart(a->weight, nearest_in(a->weight, f->weight_low, f->weight_high), 400u)}};
}

/* Whether the face is of one weight and width, not a variable one's range. */
static bool single(const provided_face *f)
{
    return f->weight_low == f->weight_high && f->width_low == f->width_high;
}

/* Whether face x is nearer the one asked than y, declared before it: of two as near, one of a
 * single weight and width before a variable one. */
static bool nearer(const provided_face *x, const provided_face *y, const asked_face *a)
{
    const face_distance dx = distance(x, a);
    const face_distance dy = distance(y, a);
    for (size_t k = 0; k < FACE_MEASURES; ++k)
    {
        if (dx.by[k] != dy.by[k])
        {
            return dx.by[k] < dy.by[k];
        }
    }
    return single(x) && !single(y);
}

/* The family's face nearest the one asked, of those holding the cluster `q` (of all, for none);
 * r->count when it has none. */
static size_t nearest_face(const litryn_font_opentype *r, size_t family, const asked_face *a,
                           const litryn_typesetting_font_request *q)
{
    size_t best = r->count;
    for (size_t i = family; i < r->count; ++i)
    {
        const provided_face *f = &r->faces[i];
        if (f->family_first == family && f->font &&
            (best == r->count || nearer(f, &r->faces[best], a)) && (!q || holds(r, i, q)))
        {
            best = i;
        }
    }
    return best;
}

/* The same, asking first the nearest of all, which mostly holds the cluster. */
static size_t family_face(const litryn_font_opentype *r, size_t family, const asked_face *a,
                          const litryn_typesetting_font_request *q)
{
    const size_t nearest = nearest_face(r, family, a, NULL);
    return nearest == r->count || holds(r, nearest, q) ? nearest : nearest_face(r, family, a, q);
}

/* The next family the text's list names, from its byte *at on, by its first face, r->count for one
 * there is not; false past the list's end. */
static bool next_listed(const litryn_font_opentype *r, const litryn_typesetting_font_request *q,
                        size_t *at, size_t *family)
{
    if (*at > q->key.family.length)
    {
        return false;
    }
    const char *name = q->family + *at;
    const size_t left = q->key.family.length - *at;
    const char *end = memchr(name, LITRYN_FONT_FAMILY_SEPARATOR, left);
    const size_t length = end ? (size_t)(end - name) : left;
    *family = family_named(r, name, length);
    *at += length + 1;
    return true;
}

/* Whether the text's list names this family. */
static bool listed(const litryn_font_opentype *r, const litryn_typesetting_font_request *q,
                   size_t family)
{
    size_t named = r->count;
    for (size_t at = 0; named != family && next_listed(r, q, &at, &named);)
    {
    }
    return named == family;
}

/* Whether the document declares the face asked, its file not usable: its problem is told there. */
static bool declared_unusable(const litryn_font_opentype *r, size_t family, const asked_face *a)
{
    for (size_t i = family; i < r->count; ++i)
    {
        const provided_face *f = &r->faces[i];
        if (f->family_first == family && !f->font && f->style == a->style &&
            (!f->weight || f->weight == a->weight) && (!f->width || f->width == a->width))
        {
            return true;
        }
    }
    return false;
}

/* Whether text set in face `index` is told that its family has not the face asked. A family its
 * list does not name, the release fallback's or the default, gives what it has; `upright`: so does
 * one asked for the italic of a script with none. */
static bool nearest_told(const litryn_font_opentype *r, const litryn_typesetting_font_request *q,
                         const asked_face *a, size_t index, bool upright)
{
    const provided_face *f = &r->faces[index];
    const face_distance off = distance(f, a);
    return ((off.by[FACE_SLANT] && !upright) || off.by[FACE_WIDTH] || off.by[FACE_WEIGHT]) &&
           listed(r, q, f->family_first) && !declared_unusable(r, f->family_first, a);
}

/* A face's value in text asking `a`: a variable face's instance has the coordinates asked on the
 * axes it has (font_resources.h), as near as it covers them. */
static litryn_u64 face_value(const litryn_font_opentype *r, const asked_face *a, size_t index)
{
    const provided_face *f = &r->faces[index];
    const unsigned weight = nearest_in(a->weight, f->weight_low, f->weight_high);
    const unsigned width = nearest_in(a->width, f->width_low, f->width_high);
    return litryn_font_face_value(index + 1,
                                  f->weight_axis ? litryn_typography_weight_of(weight) : 0u,
                                  f->width_axis ? litryn_typography_width_of(width) : 0u) |
           (f->family_first != a->own ? LITRYN_TYPESETTING_FACE_STANDS_IN : 0u) |
           (a->unknown ? LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY : 0u);
}

static bool holds_bytes(const litryn_vector *held, const char *bytes, size_t length)
{
    return held->length == length && (!length || !memcmp(held->data, bytes, length));
}

/* What the request asks, into r->asked unless it is there: a text's clusters ask the same. */
static litryn_result ask(litryn_font_opentype *r, const litryn_typesetting_font_request *q)
{
    const unsigned weight = litryn_typography_weight_number(q->key.weight);
    const unsigned width = litryn_typography_width_thousandths(q->key.width);
    asked_face *a = &r->asked;
    if (a->weight == weight && a->width == width && a->style == q->key.style &&
        holds_bytes(&r->asked_list, q->family, q->key.family.length) &&
        holds_bytes(&r->asked_language, q->language, q->key.language.length))
    {
        return LITRYN_OK;
    }
    *a = (asked_face){0};
    litryn_vector_clear(&r->asked_list);
    litryn_vector_clear(&r->asked_language);
    TRY_FONT(litryn_vector_append(&r->asked_list, q->family, q->key.family.length));
    TRY_FONT(litryn_vector_append(&r->asked_language, q->language, q->key.language.length));
    const char *place = region(q->language, q->key.language.length);
    *a = (asked_face){.weight = weight,
                      .width = width,
                      .style = q->key.style,
                      .place = place ? place : "zh-hans",
                      .placed = place != NULL,
                      .own = r->count,
                      .nearest = r->count};
    size_t family;
    for (size_t at = 0; next_listed(r, q, &at, &family);)
    {
        a->unknown |= family == r->count;
        /* A family none of whose files can be used is passed over too, each told where it is
         * declared. */
        a->own =
            a->own == r->count && family != r->count && r->faces[family].usable ? family : a->own;
    }
    a->own = a->own == r->count ? r->default_family : a->own;
    if (a->own == r->count)
    {
        return LITRYN_OK;
    }
    a->nearest = nearest_face(r, a->own, a, NULL);
    const provided_face *f = &r->faces[a->nearest];
    if (!f->language && f->style == a->style)
    {
        a->value =
            face_value(r, a, a->nearest) |
            (nearest_told(r, q, a, a->nearest, false) ? LITRYN_TYPESETTING_FACE_NEAREST : 0u);
    }
    return LITRYN_OK;
}

/* The value of the face a cluster takes where r->asked does not decide it (LANGUAGE
 * "Selection"). */
static litryn_u64 cluster_face(const litryn_font_opentype *r,
                               const litryn_typesetting_font_request *q)
{
    const asked_face *a = &r->asked;
    bool common, han;
    const hb_script_t script = cluster_script(q, &common, &han);
    size_t index = r->count;
    /* A cluster of Common and Inherited characters stays in the family before it. */
    const size_t before = (size_t)litryn_font_face_id(q->prefer.value);
    if (common && before && before <= r->count && r->faces[before - 1].font &&
        holds(r, before - 1, q))
    {
        index = family_face(r, r->faces[before - 1].family_first, a, q);
    }
    /* Else it takes the text's own family, the next of its list there are, the release fallback's
     * first with a face holding it, or the default one. */
    index = index == r->count ? family_face(r, a->own, a, q) : index;
    size_t family;
    for (size_t at = 0; index == r->count && next_listed(r, q, &at, &family);)
    {
        index = family == r->count ? index : family_face(r, family, a, q);
    }
    for (size_t i = 0; index == r->count && i < r->count; ++i)
    {
        index = r->faces[i].role == LITRYN_FONT_OPENTYPE_FALLBACK && r->faces[i].family_first == i
                    ? family_face(r, i, a, q)
                    : index;
    }
    if (index == r->count && r->default_family != r->count)
    {
        index = family_face(r, r->default_family, a, q);
    }
    if (index == r->count)
    {
        /* None holds it: the box of the face the text asks for. */
        return face_value(r, a, a->nearest) | LITRYN_TYPESETTING_FACE_LACKS;
    }
    const bool upright = a->style == LITRYN_TYPOGRAPHY_ITALIC && upright_script(script);
    return face_value(r, a, index) |
           (r->faces[index].language && !a->placed && han ? LITRYN_TYPESETTING_FACE_REGION_DEFAULT
                                                          : 0u) |
           (nearest_told(r, q, a, index, upright) ? LITRYN_TYPESETTING_FACE_NEAREST : 0u);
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
    TRY_FONT(ask(r, q));
    if (r->asked.own == r->count)
    {
        return LITRYN_OK;
    }
    /* The cluster before it may be in another family, and this one stay there. */
    const size_t before = (size_t)litryn_font_face_id(q->prefer.value);
    const bool elsewhere =
        before && before <= r->count && r->faces[before - 1].family_first != r->asked.own;
    const litryn_u64 face = r->asked.value && !elsewhere && holds(r, r->asked.nearest, q)
                                ? r->asked.value
                                : cluster_face(r, q);
    hb_font_t *font = NULL;
    TRY_FONT(face_font(r, face, &font));
    *out = (litryn_typesetting_font){.found = true, .face = {face}, .token = font};
    return LITRYN_OK;
}

litryn_font_opentype_holding litryn_font_opentype_family_holds(const litryn_font_opentype *r,
                                                               const char *family, size_t length,
                                                               litryn_u32 scalar)
{
    const size_t first = family ? family_named(r, family, length) : r->default_family;
    if (first == r->count)
    {
        return LITRYN_FONT_OPENTYPE_NO_FAMILY;
    }
    litryn_font_opentype_holding held = LITRYN_FONT_OPENTYPE_NO_FILE;
    for (size_t i = first; i < r->count && held != LITRYN_FONT_OPENTYPE_HOLDS; ++i)
    {
        const provided_face *f = &r->faces[i];
        if (f->family_first == first && f->font)
        {
            held = sets(f, scalar) ? LITRYN_FONT_OPENTYPE_HOLDS : LITRYN_FONT_OPENTYPE_LACKS;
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
        table = r->instances[i].face == litryn_font_face_outlines(face.value)
                    ? &r->instances[i].margins
                    : table;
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

size_t litryn_font_opentype_count(const litryn_font_opentype *r)
{
    return r->count;
}

litryn_result litryn_font_opentype_face_at(const litryn_font_opentype *r, size_t index,
                                           litryn_font_opentype_face *out)
{
    litryn_font_resource file;
    TRY_FONT(litryn_font_resources_get(r->resources, litryn_font_resources_namespace(r->resources),
                                       index + 1, &file));
    const provided_face *f = &r->faces[index];
    *out = (litryn_font_opentype_face){.family = f->family,
                                       .family_length = f->family_length,
                                       .weight = f->weight,
                                       .width = f->width,
                                       .style = f->style,
                                       .role = f->role,
                                       .language = f->language,
                                       .file.number = file.number};
    if (f->font)
    {
        out->file = (litryn_font_resource){.bytes = file.bytes,
                                           .length = file.length,
                                           .face_index = file.face_index,
                                           .number = file.number};
    }
    return LITRYN_OK;
}
