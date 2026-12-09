#ifndef LITRYN_FONT_OPENTYPE_H
#define LITRYN_FONT_OPENTYPE_H
#include "font_resources.h"
#include "line_geometry.h"
#include "math_layout.h"

typedef struct litryn_font_opentype litryn_font_opentype;
/* Four real faces: regular, bold, italic, bold-italic. No synthetic effects. Copies all bytes and
 * family. */
litryn_result litryn_font_opentype_create(litryn_allocator, litryn_u64 identity, const char *family,
                                          size_t family_length, const litryn_font_resource files[4],
                                          litryn_font_resource_limits, litryn_font_opentype **);

/* One real face of a family: its weight (1 to 1000) and width (thousandths of the normal width)
 * as declared, each zero where the declaration writes none: 400 and 100% for a static face, the
 * whole range of a variable face's `wght` or `wdth` axis. A written value on a variable face's axis
 * must lie in its range (else INVALID_ARGUMENT) and names that one instance. */
/* What a face is for: text (a declared or catalogue family), maths only (the release's maths face
 * and the catalogue's maths families, which never stand for text characters a family lacks), or the
 * release fallback, which text takes after its `font-family` list (LANGUAGE "Selection"). */
typedef enum litryn_font_opentype_role
{
    LITRYN_FONT_OPENTYPE_TEXT = 0,
    LITRYN_FONT_OPENTYPE_MATHS,
    LITRYN_FONT_OPENTYPE_FALLBACK
} litryn_font_opentype_role;

typedef struct litryn_font_opentype_face
{
    const char *family;
    size_t family_length;
    unsigned weight, width;
    unsigned style; /* LITRYN_TYPOGRAPHY_NORMAL_STYLE or _ITALIC. */
    litryn_font_resource file;
    litryn_font_opentype_role role;
    /* A collection's regional face: the language it stands for (`ja`, `ko`, `zh-hans`, `zh-hant`
     * or `zh-hk`), NUL-terminated and static; NULL for any other face. */
    const char *language;
    /* A declared face whose own file cannot be used, its bytes another family's face standing in
     * (LANGUAGE "Problems and their stand-ins"): text listing a later family with a usable face of
     * its weight, width and style that holds the cluster is set in that family instead. */
    bool stands_in;
} litryn_font_opentype_face;

/* Any set of faces. A request names a `font-family` list (its families separated by
 * LITRYN_FONT_FAMILY_SEPARATOR), a weight, width and style, and the cluster it sets
 * (LANGUAGE "Selection"): each listed family must have a face, else nothing is provided; the
 * cluster takes the first listed family with a face holding all its characters (a cluster of Common
 * and Inherited characters first the request's `prefer` face's family), else the first release
 * fallback family with one. Within that family the face is exact: one declaring that weight and
 * width, else the first whose ranges cover them, its face value naming the instance
 * (font_resources.h), in a collection's regions the one of the text's language; italic text of a
 * script with no italic tradition that the family has no italic face for takes its upright. A face
 * standing in yields to the next listed family with a usable face holding the cluster. A face
 * without the cluster's characters provides nothing: no synthetic bold or italic and no other
 * substitution. Face IDs follow the given order, so the same faces in the same order are the same
 * output. Copies all bytes and names, a file several faces share once. */
litryn_result litryn_font_opentype_create_faces(litryn_allocator, litryn_u64 identity,
                                                const litryn_font_opentype_face *, size_t count,
                                                litryn_font_resource_limits,
                                                litryn_font_opentype **);

/* Why one face's file cannot be used: no OpenType face with outlines (static, or variable over
 * glyf/gvar or CFF2), colour or bitmap glyphs (refused precisely), or a declared weight or width
 * outside the variable face's axis. */
typedef enum litryn_font_opentype_reason
{
    LITRYN_FONT_OPENTYPE_USABLE = 0,
    LITRYN_FONT_OPENTYPE_UNUSABLE,
    LITRYN_FONT_OPENTYPE_COLOUR,
    LITRYN_FONT_OPENTYPE_AXIS
} litryn_font_opentype_reason;

litryn_result litryn_font_opentype_refusal(const litryn_font_resource *,
                                           litryn_font_opentype_reason *);
void litryn_font_opentype_destroy(litryn_font_opentype *);
litryn_font_resources *litryn_font_opentype_resources(const litryn_font_opentype *);
litryn_result litryn_font_opentype_resolve(void *, const litryn_typesetting_font_request *,
                                           litryn_typesetting_font *);
/* Whether the provider's family `family` has a text face holding `scalar`: 1 when one does, 0
 * when none does, -1 when it has no such family (litryn_font_catalogue_fallback). */
int litryn_font_opentype_family_holds(const litryn_font_opentype *, const char *family,
                                      size_t length, litryn_u32 scalar);
/* Whether `scalar` is of script Common or Inherited, a character that stays in the family of the
 * text around it (LANGUAGE "Selection"). */
bool litryn_font_opentype_common(litryn_u32 scalar);
litryn_result litryn_font_opentype_metrics(void *,
                                           const litryn_line_geometry_font_metrics_request *,
                                           litryn_line_geometry_font_metrics *);
/* A face's units per em, OS/2 cap height (zero when its OS/2 table gives none), ascent and
 * descent, as litryn_font_opentype_metrics reads them: what sizes a drop cap. */
litryn_result litryn_font_opentype_face_metrics(void *, litryn_typesetting_face,
                                                litryn_typesetting_face_metrics *);
/* litryn_typesetting_face_margins_fn: the face's `lfbd` and `rtbd` (TEXT_COMPOSITION "Optical
 * margin alignment"), read once per face and instance, the first time asked, and held by the
 * provider, in its allocator, until it is destroyed. */
litryn_result litryn_font_opentype_face_margins(void *, litryn_typesetting_face,
                                                const litryn_typesetting_margin_glyph **out,
                                                size_t *count);
/* A face's text lines in design units, as the text writers draw a text line's from it (OpenType
 * post and OS/2, HarfBuzz's fallbacks where a value is missing): out[0] its underline's top
 * above the baseline (post underlinePosition, negative below), out[1] its thickness, out[2] its
 * strikeout's top above the baseline (OS/2 yStrikeoutPosition), out[3] its thickness, out[4] its
 * ascender. A thickness that is not positive is INVALID_ARGUMENT. */
litryn_result litryn_font_opentype_face_lines(void *, litryn_typesetting_face, int64_t out[5]);
/* litryn_typesetting_script_glyphs_fn from the face's GSUB (`sups`; `subs`, else `sinf`; `smcp` and
 * `c2sc` for small capitals). */
litryn_result litryn_font_opentype_script_glyphs(void *, litryn_typesetting_face, unsigned position,
                                                 const unsigned char *utf8, size_t length,
                                                 unsigned *out_feature);
/* The maths face (math_layout.h) of a face, bound to this provider while it lives; *found false
 * when the face has no OpenType MATH table. */
litryn_result litryn_font_opentype_math_face(void *, litryn_typesetting_face, litryn_math_face *out,
                                             bool *found);
/* The file of `provider`'s face nearest `weight` (100 to 900) and slant: of its own slant if it
 * has one, then of the weight closest, the lighter of two as close, the first of equals. The bytes
 * are the provider's, valid while it lives. INVALID_ARGUMENT for no provider or no face. */
litryn_result litryn_font_opentype_nearest_file(const litryn_font_opentype *provider,
                                                unsigned weight, bool italic,
                                                litryn_font_resource *out);
/* A provider of `base`'s faces, in their order, then `more`'s (a document's release faces: its
 * catalogue families and the maths face). Copies every face's bytes into the new provider, whose
 * resource namespace is `identity`. */
litryn_result litryn_font_opentype_with_faces(litryn_allocator, litryn_u64 identity,
                                              const litryn_font_opentype *base,
                                              const litryn_font_opentype_face *more,
                                              size_t more_count, litryn_font_opentype **out);
#endif
