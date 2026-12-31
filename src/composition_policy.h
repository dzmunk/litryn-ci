#ifndef LITRYN_COMPOSITION_POLICY_H
#define LITRYN_COMPOSITION_POLICY_H
#include "discretionary_certificate.h"
#include "document_config.h"
#include "justification.h"
#include "label_digits.h"
#include "margin_protrusion.h"
#include "tracking.h"
#ifdef LITRYN_TEXT_OPTIMIZER
#include "paragraph_optimizer.h"
#endif

/* Immutable composition adjustment data, borrowed for the synchronous operation.
 * Neither callback reads source, fonts, mutable global state or browser geometry. */
litryn_result litryn_prose_spacing(void *, const litryn_spacing_policy_request *,
                                   litryn_spacing_capacity *);
litryn_result litryn_prose_spacing_intrinsic(void *, const litryn_spacing_intrinsic_request *,
                                             litryn_spacing_intrinsic_certificate *);
/* Non-spelling-changing automatic Latin breaks. The discretionary service checks
 * font coverage/identity and shapes the actual mark in both search and replay. */
litryn_result litryn_prose_hyphen(void *, const litryn_line_discretionary_policy_request *,
                                  litryn_line_discretionary_transform *, bool *);
litryn_result litryn_prose_hyphen_intrinsic(void *, const litryn_discretionary_intrinsic_request *,
                                            litryn_discretionary_intrinsic_certificate *);
litryn_result litryn_prose_expansion(void *, const litryn_font_expansion_policy_request *,
                                     litryn_font_expansion_limit *);

/* Letter spacing's basis (LANGUAGE §6): each face's own U+0020 advance, unexpanded, in its
 * design units; zero for a face without one. Faces in ascending value order. */
typedef struct litryn_prose_face_space
{
    litryn_typesetting_face face;
    litryn_u32 units_per_em;
    int64_t space_advance;
} litryn_prose_face_space;

typedef struct litryn_prose_letter_spacing
{
    const litryn_composition_spec *spec;
    const litryn_prose_face_space *faces;
    size_t face_count;
} litryn_prose_letter_spacing;

/* Letter spacing between two clusters of one face and size: the spec's range as hundredths of a
 * percent of the face's space at that size, each side rounded once from the rounded space. User
 * is a litryn_prose_letter_spacing; a face it does not list has no capacity. */
litryn_result litryn_prose_tracking(void *, const litryn_tracking_policy_request *,
                                    litryn_tracking_capacity *);
/* A run's desired spacing (LANGUAGE §6, litryn_desired_fn): the spec's desired word spacing, and
 * its desired letter spacing as a share of the face's space at the run's size, round(round(space ×
 * size / upem) × share), for Latin left-to-right text of a face it lists that is no tab or drop
 * cap. User is a litryn_prose_letter_spacing. */
litryn_result litryn_prose_desired(void *, const litryn_desired_request *,
                                   litryn_desired_spacing *);

/* One face's own optical margin data (litryn_typesetting_face_margins_fn), borrowed. */
typedef struct litryn_prose_face_margins
{
    litryn_typesetting_face face;
    const litryn_typesetting_margin_glyph *glyphs;
    size_t count;
} litryn_prose_face_margins;

/* What a protruded paragraph's edges hang by (TEXT_COMPOSITION "Optical margin alignment"): each
 * edge by its paragraph's `protrusion-amounts` table for the one scalar its cluster displays where
 * the table sets that side, else by its face's own margin data for its outermost glyph on that
 * side where the face lists it, otherwise by microtype's default amounts. `faces` lists only faces
 * with margin data, in ascending value order; `amounts` is the settled table, none when empty;
 * NULL spec is the defaults': not justified, each line at its start. */
typedef struct litryn_prose_margins
{
    const litryn_composition_spec *spec;
    const litryn_prose_face_margins *faces;
    size_t face_count;
    const litryn_protrusion_amount *amounts;
    size_t amount_count;
    bool right_to_left; /* The paragraph's direction: which edge `spec`'s lines stand at. */
} litryn_prose_margins;

/* Whose margin data the faces have (litryn_typesetting_face_margins_fn). */
typedef struct litryn_prose_face_reader
{
    litryn_typesetting_face_margins_fn read;
    void *user;
} litryn_prose_face_reader;

/* Which of the ten digits, by these glyphs of a face, hang otherwise than the 0 at an edge of a
 * line of the question's text: a bit for each. User is a litryn_prose_face_reader. */
litryn_result litryn_prose_digits_hang(void *, const litryn_label_question *,
                                       litryn_typesetting_face,
                                       const litryn_typesetting_digit_glyphs *, litryn_u16 *own);
/* User is a litryn_prose_margins, or NULL for microtype's amounts alone. */
litryn_result litryn_prose_fitting(void *, const litryn_optical_fitting_request *,
                                   litryn_optical_fitting_allowance *);
litryn_result litryn_prose_protrusion(void *, const litryn_margin_protrusion_policy_request *,
                                      litryn_margin_protrusion_limit *);
#ifdef LITRYN_TEXT_OPTIMIZER
litryn_result litryn_prose_fitting_intrinsic(void *, const litryn_fitting_intrinsic_request *,
                                             litryn_fitting_intrinsic_certificate *);
litryn_result litryn_prose_expansion_intrinsic(void *,
                                               const litryn_font_expansion_intrinsic_request *,
                                               litryn_font_expansion_intrinsic_certificate *);
litryn_result litryn_prose_tracking_intrinsic(void *, const litryn_tracking_intrinsic_request *,
                                              litryn_tracking_intrinsic_certificate *);
#endif
#endif
