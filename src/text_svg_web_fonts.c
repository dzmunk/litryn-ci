/* Faces for reflowable output (OUTPUT "HTML and EPUB"): HarfBuzz's subsetter cuts a face to the
 * characters its text holds, keeping its character map and layout so the reader sets them. */
#include "text_svg_web_fonts.h"
#include "font_opentype_internal.h"
#include <hb-ot.h>
#include <hb-subset.h>
#include <hb.h>

/* Each of `face`'s axes pinned where the instance `font` sets it. */
static litryn_result pin_axes(hb_subset_input_t *input, hb_face_t *face, hb_font_t *font)
{
    unsigned axes = 0;
    const float *coordinates = hb_font_get_var_coords_design(font, &axes);
    hb_ot_var_axis_info_t info[16];
    for (unsigned start = 0; start < axes;)
    {
        unsigned count = sizeof(info) / sizeof(info[0]);
        (void)hb_ot_var_get_axis_infos(face, start, &count, info);
        if (!count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (unsigned k = 0; k < count && start + k < axes; ++k)
        {
            if (!hb_subset_input_pin_axis_location(input, face, info[k].tag,
                                                   coordinates[start + k]))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        start += count;
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_web_subset(const litryn_font_resource *resource, litryn_u64 face,
                                         const uint32_t *scalars, size_t count, litryn_vector *out)
{
    if (!resource || !out || out->element_size != 1 || (count && !scalars))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    hb_font_t *base = NULL;
    litryn_result r = litryn_font_opentype_open(resource, &base);
    if (r != LITRYN_OK)
    {
        return r;
    }
    hb_face_t *source = hb_font_get_face(base);
    hb_subset_input_t *input = hb_subset_input_create_or_fail();
    r = input ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
    if (r == LITRYN_OK)
    {
        hb_set_t *unicodes = hb_subset_input_unicode_set(input);
        for (size_t i = 0; i < count; ++i)
        {
            hb_set_add(unicodes, scalars[i]);
        }
        /* Every name: the copyright, trademark and licence records go with the font. */
        hb_set_add_range(hb_subset_input_set(input, HB_SUBSET_SETS_NAME_ID), 0, 0x7fff);
        hb_subset_input_set_flags(input,
                                  HB_SUBSET_FLAGS_NO_HINTING | HB_SUBSET_FLAGS_DOWNGRADE_CFF2);
        r = hb_set_allocation_successful(unicodes) ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (r == LITRYN_OK && hb_ot_var_has_data(source))
    {
        hb_font_t *instance = NULL;
        r = litryn_font_opentype_instance(base, face, &instance);
        r = r == LITRYN_OK ? pin_axes(input, source, instance) : r;
        if (instance)
        {
            litryn_font_opentype_release(base, instance);
        }
    }
    hb_face_t *subset = r == LITRYN_OK ? hb_subset_or_fail(source, input) : NULL;
    r = r == LITRYN_OK && !subset ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    hb_blob_t *blob = subset ? hb_face_reference_blob(subset) : NULL;
    unsigned length = 0;
    const char *bytes = blob ? hb_blob_get_data(blob, &length) : NULL;
    r = r == LITRYN_OK && (!bytes || !length) ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    r = r == LITRYN_OK ? litryn_vector_append(out, bytes, length) : r;
    hb_blob_destroy(blob);
    hb_face_destroy(subset);
    hb_subset_input_destroy(input);
    hb_font_destroy(base);
    return r;
}
