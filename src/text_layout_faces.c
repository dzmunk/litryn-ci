#include "text_layout_internal.h"
#include <string.h>

/* Each shaped face's own U+0020 advance, in ascending face order, for letter spacing. */
litryn_result litryn_layout_face_spaces(litryn_allocator a, const litryn_text_layout_request *q,
                                        const litryn_typesetting_view *shaped,
                                        litryn_prose_face_space **out, size_t *count,
                                        size_t *capacity)
{
    size_t distinct = 0;
    for (size_t i = 0; i < shaped->run_count;)
    {
        const litryn_typesetting_run_group group = litryn_typesetting_group_at(shaped, i);
        i = group.past;
        distinct += group.face.value != 0;
    }
    *out = NULL;
    *count = *capacity = 0;
    if (!distinct)
    {
        return LITRYN_OK;
    }
    litryn_prose_face_space *faces = NULL;
    if (distinct > SIZE_MAX / sizeof(*faces))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result s = litryn_allocate(a, distinct * sizeof(*faces),
                                      _Alignof(litryn_prose_face_space), (void **)&faces);
    if (s != LITRYN_OK)
    {
        return s;
    }
    size_t n = 0;
    for (size_t i = 0; i < shaped->run_count;)
    {
        const litryn_typesetting_run_group group = litryn_typesetting_group_at(shaped, i);
        i = group.past;
        const litryn_typesetting_face face = group.face;
        size_t at = 0;
        while (at < n && faces[at].face.value < face.value)
        {
            ++at;
        }
        if (!face.value || (at < n && faces[at].face.value == face.value))
        {
            continue;
        }
        litryn_typesetting_face_metrics m = {0};
        s = q->face_metrics(q->face_metrics_user, face, &m);
        if (s != LITRYN_OK)
        {
            litryn_deallocate(a, faces, distinct * sizeof(*faces),
                              _Alignof(litryn_prose_face_space));
            return s;
        }
        memmove(faces + at + 1, faces + at, (n - at) * sizeof(*faces));
        faces[at] = (litryn_prose_face_space){face, m.units_per_em, m.space_advance};
        ++n;
    }
    *out = faces;
    *count = n;
    *capacity = distinct;
    return LITRYN_OK;
}

/* Each shaped face with its own optical margin data (OpenType `lfbd` and `rtbd`), in ascending face
 * order, for protrusion; faces without any are left out, and with none nothing is allocated. */
litryn_result litryn_layout_face_margins(litryn_allocator a, const litryn_text_layout_request *q,
                                         const litryn_typesetting_view *shaped,
                                         litryn_prose_face_margins **out, size_t *count,
                                         size_t *capacity)
{
    *out = NULL;
    *count = *capacity = 0;
    /* Runs of one face stand together: asking at each change of face finds whether any has some. */
    bool any = false;
    size_t distinct = 0;
    litryn_u64 last = 0;
    for (size_t i = 0; i < shaped->run_count;)
    {
        const litryn_typesetting_run_group group = litryn_typesetting_group_at(shaped, i);
        i = group.past;
        const litryn_typesetting_face face = group.face;
        distinct += face.value != 0;
        if (!face.value || face.value == last)
        {
            continue;
        }
        last = face.value;
        const litryn_typesetting_margin_glyph *glyphs = NULL;
        size_t glyph_count = 0;
        const litryn_result s = q->face_margins(q->face_margins_user, face, &glyphs, &glyph_count);
        if (s != LITRYN_OK)
        {
            return s;
        }
        any |= glyph_count != 0;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    litryn_prose_face_margins *faces = NULL;
    if (distinct > SIZE_MAX / sizeof(*faces))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_result made = litryn_allocate(
        a, distinct * sizeof(*faces), _Alignof(litryn_prose_face_margins), (void **)&faces);
    if (made != LITRYN_OK)
    {
        return made;
    }
    size_t n = 0;
    for (size_t i = 0; i < shaped->run_count;)
    {
        const litryn_typesetting_run_group group = litryn_typesetting_group_at(shaped, i);
        i = group.past;
        const litryn_typesetting_face face = group.face;
        size_t at = 0;
        while (at < n && faces[at].face.value < face.value)
        {
            ++at;
        }
        if (!face.value || (at < n && faces[at].face.value == face.value))
        {
            continue;
        }
        const litryn_typesetting_margin_glyph *glyphs = NULL;
        size_t glyph_count = 0;
        const litryn_result s = q->face_margins(q->face_margins_user, face, &glyphs, &glyph_count);
        if (s != LITRYN_OK)
        {
            litryn_deallocate(a, faces, distinct * sizeof(*faces),
                              _Alignof(litryn_prose_face_margins));
            return s;
        }
        memmove(faces + at + 1, faces + at, (n - at) * sizeof(*faces));
        faces[at] = (litryn_prose_face_margins){face, glyphs, glyph_count};
        ++n;
    }
    /* Only the faces with some, still in order. */
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (faces[i].count)
        {
            faces[kept++] = faces[i];
        }
    }
    *out = faces;
    *count = kept;
    *capacity = distinct;
    return LITRYN_OK;
}
