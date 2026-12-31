#ifndef LITRYN_FONT_OPENTYPE_H
#define LITRYN_FONT_OPENTYPE_H
#include "font_resources.h"
#include "line_geometry.h"
#include "math_layout.h"

typedef struct litryn_font_opentype litryn_font_opentype;
/* The default family from four real faces: regular, bold, italic, bold-italic. No synthetic
 * effects. Copies all bytes and family. */
litryn_result litryn_font_opentype_create(litryn_allocator, litryn_u64 identity, const char *family,
                                          size_t family_length, const litryn_font_resource files[4],
                                          litryn_font_resource_limits, litryn_font_opentype **);

/* One real face of a family: its weight (1 to 1000) and width (thousandths of the normal width)
 * as declared, each zero where the declaration writes none: 400 and 100% for a static face, the
 * whole range of a variable face's `wght` or `wdth` axis. A written value on a variable face's axis
 * must lie in its range (else INVALID_ARGUMENT) and names that one instance. */
/* What a face is for: text (a declared or catalogue family), maths only (the release's maths face
 * and the catalogue's maths families, which never stand for text characters a family lacks), the
 * release fallback, which text takes after its `font-family` list, or the release's default
 * family, in which text whose list names no family there is stands (LANGUAGE "Selection"). */
typedef enum litryn_font_opentype_role
{
    LITRYN_FONT_OPENTYPE_TEXT = 0,
    LITRYN_FONT_OPENTYPE_MATHS,
    LITRYN_FONT_OPENTYPE_FALLBACK,
    LITRYN_FONT_OPENTYPE_DEFAULT
} litryn_font_opentype_role;

typedef struct litryn_font_opentype_face
{
    const char *family;
    size_t family_length;
    unsigned weight, width;
    unsigned style; /* LITRYN_TYPOGRAPHY_NORMAL_STYLE or _ITALIC. */
    litryn_font_opentype_role role;
    /* No bytes for a declared face whose file cannot be used (LANGUAGE "Problems and their
     * stand-ins"): it keeps its ID and nothing is set in it. */
    litryn_font_resource file;
    /* A collection's regional face: the language it stands for (`ja`, `ko`, `zh-hans`, `zh-hant`
     * or `zh-hk`), NUL-terminated and static; NULL for any other face. */
    const char *language;
} litryn_font_opentype_face;

/* Any set of faces, one with a file among them; the faces of one name and role are a family. A
 * request names a `font-family` list (its families separated by LITRYN_FONT_FAMILY_SEPARATOR), a
 * weight, width and style, and the cluster it sets (LANGUAGE "Selection").
 * A listed family there is not is passed over (LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY on every
 * face of that list), as is one none of whose faces has a file; the default family stands for a
 * list none of whose families is left, or without one the first family for text.
 * The cluster takes the first family left with a face holding all its characters (a cluster of
 * Common and Inherited characters first the request's `prefer` face's family), else the first
 * release fallback family with one, else the default family; characters that show nothing by
 * themselves count as held. One none holds takes the first family left (_LACKS).
 * Within its family it takes the face nearest the one asked: in a collection's regions the one of
 * the text's language, then of the slant asked when the family has it, then of the nearest width,
 * then of the nearest weight, of two as near the one further from normal (above, for normal
 * itself), then a face of one weight and width before a variable one's range, then the first
 * given. A variable face's value names its instance nearest the one asked (font_resources.h).
 * _NEAREST marks a face of a listed family that is not the one asked, but for italic text of a
 * script with no italic tradition, which its family's upright sets, and where the face asked was
 * given without a file.
 * Nothing is synthesized. `found` is false only where no family can stand for the list. Face IDs
 * follow the given order, so the same faces in the same order are the same output. Copies all
 * bytes and names, a file several faces share once. */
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

/* Whether the provider's family of this name, the default one for NULL, has a face holding
 * `scalar`: there may be no such family, or none of its declared files can be used. */
typedef enum litryn_font_opentype_holding
{
    LITRYN_FONT_OPENTYPE_HOLDS = 0,
    LITRYN_FONT_OPENTYPE_LACKS,
    LITRYN_FONT_OPENTYPE_NO_FAMILY,
    LITRYN_FONT_OPENTYPE_NO_FILE
} litryn_font_opentype_holding;

litryn_font_opentype_holding litryn_font_opentype_family_holds(const litryn_font_opentype *,
                                                               const char *family, size_t length,
                                                               litryn_u32 scalar);
/* Whether `scalar` shows nothing by itself: a soft hyphen, a joiner, a direction mark, a variation
 * selector. Every face sets it, as nothing where it has no glyph for it. */
bool litryn_font_opentype_shows_nothing(litryn_u32 scalar);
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
/* The provider's faces, in the order given, and one of them as it was given, its bytes the
 * provider's and valid while it lives. */
size_t litryn_font_opentype_count(const litryn_font_opentype *);
litryn_result litryn_font_opentype_face_at(const litryn_font_opentype *, size_t index,
                                           litryn_font_opentype_face *out);
#endif
