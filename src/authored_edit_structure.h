#ifndef LITRYN_AUTHORED_EDIT_STRUCTURE_H
#define LITRYN_AUTHORED_EDIT_STRUCTURE_H

#include "authored_edit_private.h"

/* Router components borrow a request already checked for metadata, association
 * and literal validity (replacement_horizontal is that exact payload's fact).
 * Marker planning additionally proves current structure. Each owns/releases its
 * candidate/projection on all exits; only finalized owned plans escape. Inputs
 * need live source/syntax/result until return; plans retain no temporary pointers.
 * Failure leaves caller outputs unchanged. No source publication occurs here. */
litryn_result litryn_edit_plan_empty_body(litryn_allocator allocator,
                                          const litryn_authored_text_edit_request *request,
                                          bool replacement_horizontal,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_edit_plan_blankline(litryn_allocator allocator,
                                         const litryn_authored_text_edit_request *request,
                                         bool enter, litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement);

/* Structural composition for Enter: borrow the same validated request and
 * supplied emitted spelling; current body/neighbor checks remain here. These
 * routines own temporary candidate storage and release it on every exit.
 * Success transfers one finalized plan to the caller; no source commit occurs.
 * Measurement is an operation-local value. Inputs need survive only this call. */
litryn_result litryn_edit_position_plan(litryn_allocator allocator,
                                        const litryn_authored_text_edit_request *request,
                                        size_t start, size_t end, const unsigned char *payload,
                                        size_t payload_length, bool following_gap,
                                        litryn_authored_edit_measurement measurement,
                                        litryn_authored_text_edit_plan **out_plan,
                                        litryn_authored_edit_disposition *out_disposition,
                                        litryn_authored_edit_capability *out_capability,
                                        litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_edit_position_after(litryn_allocator allocator,
                                         const litryn_authored_text_edit_request *request,
                                         size_t position,
                                         litryn_authored_edit_measurement measurement,
                                         litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement);

litryn_result
litryn_edit_position_marker(litryn_allocator, const litryn_authored_text_edit_request *, size_t,
                            litryn_authored_edit_measurement, litryn_authored_text_edit_plan **,
                            litryn_authored_edit_disposition *, litryn_authored_edit_capability *,
                            litryn_authored_edit_measurement *);
#endif
