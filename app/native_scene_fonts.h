/* The faces reflowable output embeds (OUTPUT "HTML and EPUB"): a scene's faces, each cut to the
 * characters set in it and renamed, so a reader sets its text in the faces the pages use. */
#ifndef LITRYN_NATIVE_SCENE_FONTS_H
#define LITRYN_NATIVE_SCENE_FONTS_H

#include "native_scene_internal.h"

/* A family the output's styles name: its bytes, UTF-8. */
typedef struct litryn_native_family
{
    const unsigned char *name;
    size_t length;
} litryn_native_family;

/* An embedded face: a font of the family `family` names in `families`, "Litryn Face N" (N one
 * more than `family`), at its weight and style, which the style sheet declares. */
typedef struct litryn_native_web_face
{
    size_t family;
    unsigned weight;
    bool italic;
    bool cff; /* CFF outlines (an OpenType font), else TrueType. */
    litryn_vector bytes;
} litryn_native_web_face;

/* A face drawn in, with the characters set in it. */
typedef struct litryn_native_seen_face
{
    litryn_u64 face;
    size_t child;        /* A story whose display draws it: its resources hold the face. */
    unsigned char *bits; /* One for each Unicode scalar: each scalar set in it. */
    size_t count;
} litryn_native_seen_face;

/* Each face the reading text on pages [first, first + count) of scene `s`, all exact, is set in
 * (furniture left out), with its characters, added to `seen` (a vector of litryn_native_seen_face,
 * which the caller releases whatever the result). */
litryn_result litryn_native_scene_faces_see(const litryn_native_scene *s, litryn_allocator,
                                            size_t first, size_t count, litryn_vector *seen);
void litryn_native_seen_faces_release(litryn_allocator, litryn_vector *seen);
/* Each of the faces `seen` in scenes of the document of `s` whose family is one of `families`, in
 * the order of the faces' values, appended to `out` (a vector of litryn_native_web_face): one whose
 * name table names the SIL Open Font License and whose OS/2 permissions let a document embed and
 * subset it, cut to the scalars set in it (litryn_text_svg_web_subset) and renamed
 * (litryn_sfnt_rename), its copyright and licence records kept. `seen` is left in that order. A
 * face that is not, or that the subsetter refuses, is left out: the reader's faces set its text.
 * LIMIT when the faces would hold more than `limit` bytes; on any failure `out` holds what it held.
 * The same scene gives the same bytes. */
litryn_result litryn_native_scene_web_faces(const litryn_native_scene *s, litryn_allocator,
                                            litryn_vector *seen,
                                            const litryn_native_family *families,
                                            size_t family_count, size_t limit, litryn_vector *out);
void litryn_native_web_faces_release(litryn_vector *faces);

#endif
