#include "typesetting_harfbuzz.h"
#include "litryn/vector.h"
#include <hb.h>
#include <limits.h>
#include <string.h>

#if HB_VERSION_MAJOR != 14 || HB_VERSION_MINOR != 5 || HB_VERSION_MICRO != 0
#error "Litryn Unicode-18 typesetting requires exactly HarfBuzz 14.5.0"
#endif

/* The exactly pinned HarfBuzz buffer retains five context scalars per side.
 * Assemble that window from borrowed slices, without copying an entire context.
 * Input context is valid UTF-8 under the generic shaping contract. */
/* The OpenType tag of feature bit `bit` (LITRYN_TYPOGRAPHY_FEATURE_*). */
static hb_tag_t feature_tag(unsigned bit)
{
    static const char tags[][5] = {"liga", "clig", "dlig", "kern", "smcp", "c2sc", "lnum",
                                   "onum", "pnum", "tnum", "frac", "ordn", "swsh"};
    if (bit < LITRYN_TYPOGRAPHY_FEATURE_SS01)
    {
        return HB_TAG(tags[bit][0], tags[bit][1], tags[bit][2], tags[bit][3]);
    }
    if (bit >= LITRYN_TYPOGRAPHY_FEATURE_SUPS)
    {
        return bit == LITRYN_TYPOGRAPHY_FEATURE_SUPS   ? HB_TAG('s', 'u', 'p', 's')
               : bit == LITRYN_TYPOGRAPHY_FEATURE_SUBS ? HB_TAG('s', 'u', 'b', 's')
                                                       : HB_TAG('s', 'i', 'n', 'f');
    }
    const unsigned set = bit - LITRYN_TYPOGRAPHY_FEATURE_SS01 + 1;
    return HB_TAG('s', 's', '0' + set / 10, '0' + set % 10);
}

static void context_tail(unsigned char bytes[20], size_t *used, size_t *scalars,
                         litryn_typesetting_text_slice slice)
{
    size_t end = slice.length;
    while (end != 0 && *scalars < 5)
    {
        size_t start = end - 1;
        while (start != 0 && (slice.bytes[start] & 0xc0U) == 0x80U)
        {
            --start;
        }
        size_t n = end - start;
        if (n > 4 || n > 20 - *used)
        {
            return;
        }
        *used += n;
        memcpy(bytes + 20 - *used, slice.bytes + start, n);
        ++*scalars;
        end = start;
    }
}

static void context_head(unsigned char bytes[20], size_t *used, size_t *scalars,
                         litryn_typesetting_text_slice slice)
{
    size_t start = 0;
    while (start < slice.length && *scalars < 5)
    {
        size_t end = start + 1;
        while (end < slice.length && (slice.bytes[end] & 0xc0U) == 0x80U)
        {
            ++end;
        }
        size_t n = end - start;
        if (n > 4 || n > 20 - *used)
        {
            return;
        }
        memcpy(bytes + *used, slice.bytes + start, n);
        *used += n;
        ++*scalars;
        start = end;
    }
}

litryn_result litryn_typesetting_harfbuzz_shape(void *user,
                                                const litryn_typesetting_shape_request *request,
                                                litryn_typesetting_emit_fn emit, void *sink,
                                                bool *accepted)
{
    const litryn_typesetting_harfbuzz_context *context = user;
    if (context == NULL || !litryn_allocator_is_valid(context->allocator) || request == NULL ||
        (request->pre_context_count != 0 && request->pre_context == NULL) ||
        (request->post_context_count != 0 && request->post_context == NULL) || emit == NULL ||
        accepted == NULL || request->utf8 == NULL ||
        request->logical_start < request->context_start ||
        request->logical_start - request->context_start > request->context_length ||
        request->logical_length >
            request->context_length - (request->logical_start - request->context_start) ||
        (request->direction != LITRYN_TYPESETTING_LTR &&
         request->direction != LITRYN_TYPESETTING_RTL) ||
        (request->key.language.length != 0 && request->language == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < request->pre_context_count; ++i)
    {
        if (request->pre_context[i].length != 0 && request->pre_context[i].bytes == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < request->post_context_count; ++i)
    {
        if (request->post_context[i].length != 0 && request->post_context[i].bytes == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (request->context_length > INT_MAX || request->logical_length > INT_MAX ||
        request->key.language.length > INT_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned major;
    unsigned minor;
    unsigned micro;
    hb_version(&major, &minor, &micro);
    if (major != 14 || minor != 5 || micro != 0 || request->font_token == NULL)
    {
        *accepted = false;
        return LITRYN_OK;
    }
    hb_font_t *parent = request->font_token;
    const unsigned upem = hb_face_get_upem(hb_font_get_face(parent));
    if (upem == 0 || upem > INT_MAX)
    {
        *accepted = false;
        return LITRYN_OK;
    }
    hb_font_t *font = hb_font_create_sub_font(parent);
    if (font == hb_font_get_empty())
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_font_set_scale(font, (int)upem, (int)upem);
    hb_buffer_t *buffer = hb_buffer_create();
    if (buffer == hb_buffer_get_empty())
    {
        hb_font_destroy(font);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_result status = LITRYN_OK;
    litryn_vector wire = {0};
    bool shaped = false;
    const size_t offset = request->logical_start - request->context_start;
    hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_set_direction(
        buffer, request->direction == LITRYN_TYPESETTING_RTL ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    const unsigned char *tag = request->script.tag;
    const hb_tag_t script = ((hb_tag_t)tag[0] << 24) | ((hb_tag_t)tag[1] << 16) |
                            ((hb_tag_t)tag[2] << 8) | (hb_tag_t)tag[3];
    hb_buffer_set_script(buffer, hb_script_from_iso15924_tag(script));
    hb_buffer_set_language(
        buffer, hb_language_from_string(request->language, (int)request->key.language.length));
    hb_buffer_flags_t flags = HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT;
    if (request->beginning)
    {
        flags |= HB_BUFFER_FLAG_BOT;
    }
    if (request->ending)
    {
        flags |= HB_BUFFER_FLAG_EOT;
    }
    hb_buffer_set_flags(buffer, flags);
    /* Separate context slices are a generic buffer facility, not a discretionary
     * policy. Keep original add_utf8 behavior when no extra slices are supplied. */
    if (request->pre_context_count == 0 && request->post_context_count == 0)
    {
        hb_buffer_add_utf8(buffer, (const char *)request->utf8 + request->context_start,
                           (int)request->context_length, (unsigned)offset,
                           (int)request->logical_length);
    }
    else
    {
        unsigned char pre[20];
        unsigned char post[20];
        size_t pn = 0;
        size_t ps = 0;
        size_t sn = 0;
        size_t ss = 0;
        context_tail(
            pre, &pn, &ps,
            (litryn_typesetting_text_slice){request->utf8 + request->context_start, offset});
        for (size_t i = request->pre_context_count; i != 0 && ps < 5; --i)
        {
            context_tail(pre, &pn, &ps, request->pre_context[i - 1]);
        }
        size_t after = request->logical_start + request->logical_length;
        context_head(post, &sn, &ss,
                     (litryn_typesetting_text_slice){request->utf8 + after,
                                                     request->context_length - offset -
                                                         request->logical_length});
        for (size_t i = 0; i < request->post_context_count && ss < 5; ++i)
        {
            context_head(post, &sn, &ss, request->post_context[i]);
        }
        hb_buffer_add_utf8(buffer, (const char *)pre + 20 - pn, (int)pn, (unsigned)pn, 0);
        hb_buffer_add_utf8(buffer, (const char *)request->utf8 + request->logical_start,
                           (int)request->logical_length, 0, (int)request->logical_length);
        hb_buffer_add_utf8(buffer, (const char *)post, (int)sn, 0, 0);
    }
    unsigned count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);
    for (unsigned i = 0; i < count; ++i)
    {
        if (request->pre_context_count == 0 && request->post_context_count == 0)
        {
            info[i].cluster -= (unsigned)offset;
        }
        /* A tab is shaped as a space, its own cluster; its line sets its advance (LANGUAGE_12
         * §4). Fonts map no glyph to U+0009. */
        if (info[i].codepoint == '\t')
        {
            info[i].codepoint = ' ';
        }
    }
    if (!hb_buffer_allocation_successful(buffer))
    {
        status = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (status == LITRYN_OK)
    {
        /* The OpenType features asked on and off (LANGUAGE_12 §6); none shapes as the face
         * defaults. */
        hb_feature_t features[LITRYN_TYPOGRAPHY_FEATURE_COUNT];
        unsigned feature_count = 0;
        for (unsigned bit = 0; bit < LITRYN_TYPOGRAPHY_FEATURE_COUNT; ++bit)
        {
            const litryn_u64 mask = (litryn_u64)1 << bit;
            if ((request->key.features_on | request->key.features_off) & mask)
            {
                features[feature_count++] =
                    (hb_feature_t){.tag = feature_tag(bit),
                                   .value = (request->key.features_on & mask) ? 1u : 0u,
                                   .start = HB_FEATURE_GLOBAL_START,
                                   .end = HB_FEATURE_GLOBAL_END};
            }
        }
        shaped =
            hb_shape_full(font, buffer, feature_count ? features : NULL, feature_count, NULL) != 0;
        if (!hb_buffer_allocation_successful(buffer))
        {
            status = LITRYN_ERROR_OUT_OF_MEMORY;
        }
    }
    if (status == LITRYN_OK && shaped)
    {
        info = hb_buffer_get_glyph_infos(buffer, &count);
        const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer, NULL);
        if (!hb_buffer_allocation_successful(buffer))
        {
            status = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&wire, context->allocator,
                                        sizeof(litryn_typesetting_shaper_glyph),
                                        _Alignof(litryn_typesetting_shaper_glyph));
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_reserve(&wire, count);
        }
        for (unsigned i = 0; status == LITRYN_OK && i < count; ++i)
        {
            litryn_typesetting_shaper_glyph glyph = {
                .glyph = info[i].codepoint,
                .cluster_start = info[i].cluster,
                .x_advance = positions[i].x_advance,
                .y_advance = positions[i].y_advance,
                .x_offset = positions[i].x_offset,
                .y_offset = positions[i].y_offset,
                .flags =
                    (hb_glyph_info_get_glyph_flags(&info[i]) & HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0
                        ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK
                        : 0};
            if ((hb_glyph_info_get_glyph_flags(&info[i]) & HB_GLYPH_FLAG_UNSAFE_TO_CONCAT) != 0)
            {
                glyph.flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            }
            status = litryn_vector_append(&wire, &glyph, 1);
        }
        if (status == LITRYN_OK)
        {
            status =
                emit(sink, wire.data, wire.length, upem, LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
        }
    }
    litryn_vector_destroy(&wire);
    hb_buffer_destroy(buffer);
    hb_font_destroy(font);
    if (status == LITRYN_OK)
    {
        *accepted = shaped;
    }
    return status;
}
