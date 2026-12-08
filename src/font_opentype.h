#ifndef LITRYN_FONT_OPENTYPE_H
#define LITRYN_FONT_OPENTYPE_H
#include "font_resources.h"
#include "line_geometry.h"
#include "math_layout.h"

typedef struct litryn_font_opentype litryn_font_opentype;
/* Four real default instances: regular, bold, italic, bold-italic. No synthetic
 * effects or variation coordinates are admitted. Copies all bytes and family. */
litryn_result litryn_font_opentype_create(litryn_allocator, litryn_u64 identity, const char *family,
                                          size_t family_length, const litryn_font_resource files[4],
                                          litryn_font_resource_limits, litryn_font_opentype **);

/* One real default instance of a family at one weight and style. */
typedef struct litryn_font_opentype_face
{
    const char *family;
    size_t family_length;
    unsigned weight; /* LITRYN_TYPOGRAPHY_NORMAL_WEIGHT or _BOLD. */
    unsigned style;  /* LITRYN_TYPOGRAPHY_NORMAL_STYLE or _ITALIC. */
    litryn_font_resource file;
} litryn_font_opentype_face;

/* Any set of faces. A request names a family, weight and style exactly, and a family without that
 * face, or a face without the text's characters, provides nothing: no synthetic bold or italic and
 * no substitution. Face IDs follow the given order, so the same faces in the same order are the
 * same output. Copies all bytes and names. */
litryn_result litryn_font_opentype_create_faces(litryn_allocator, litryn_u64 identity,
                                                const litryn_font_opentype_face *, size_t count,
                                                litryn_font_resource_limits,
                                                litryn_font_opentype **);
void litryn_font_opentype_destroy(litryn_font_opentype *);
litryn_font_resources *litryn_font_opentype_resources(const litryn_font_opentype *);
litryn_result litryn_font_opentype_resolve(void *, const litryn_typesetting_font_request *,
                                           litryn_typesetting_font *);
litryn_result litryn_font_opentype_metrics(void *,
                                           const litryn_line_geometry_font_metrics_request *,
                                           litryn_line_geometry_font_metrics *);
/* A face's units per em, OS/2 cap height (zero when its OS/2 table gives none), ascent and
 * descent, as litryn_font_opentype_metrics reads them: what sizes a drop cap. */
litryn_result litryn_font_opentype_face_metrics(void *, litryn_typesetting_face,
                                                litryn_typesetting_face_metrics *);
/* litryn_typesetting_script_glyphs_fn from the face's GSUB (`sups`; `subs`, else `sinf`). */
litryn_result litryn_font_opentype_script_glyphs(void *, litryn_typesetting_face, unsigned position,
                                                 const unsigned char *utf8, size_t length,
                                                 unsigned *out_feature);
/* The maths face (math_layout.h) of a face, bound to this provider while it lives; *found false
 * when the face has no OpenType MATH table. */
litryn_result litryn_font_opentype_math_face(void *, litryn_typesetting_face, litryn_math_face *out,
                                             bool *found);
/* A provider of `base`'s faces, in their order, then the release's maths face from `math`
 * (family LITRYN_MATH_RELEASE_FAMILY, normal weight and style): for a document holding maths.
 * Copies every face's bytes into the new provider, whose resource namespace is `identity`. */
litryn_result litryn_font_opentype_with_math(litryn_allocator, litryn_u64 identity,
                                             const litryn_font_opentype *base,
                                             litryn_font_resource math, litryn_font_opentype **out);
#endif
