/* Test/benchmark matrix dispatch only. Production callers use named operations. */
#ifndef LITRYN_TEST_INLINE_FORMAT_H
#define LITRYN_TEST_INLINE_FORMAT_H

#include "authored_edit.h"

static litryn_result
test_inline_format_plan_create(litryn_allocator allocator, litryn_authored_wrapper_kind kind,
                               const litryn_authored_inline_format_request *request,
                               litryn_authored_text_edit_plan **out_plan,
                               litryn_authored_edit_disposition *out_disposition,
                               litryn_authored_edit_capability *out_capability,
                               litryn_authored_edit_measurement *out_measurement)
{
    switch (kind)
    {
        case LITRYN_AUTHORED_WRAPPER_STRONG:
            return litryn_authored_strong_plan_create(allocator, request, out_plan, out_disposition,
                                                      out_capability, out_measurement);
        case LITRYN_AUTHORED_WRAPPER_EMPHASIS:
            return litryn_authored_emphasis_plan_create(
                allocator, request, out_plan, out_disposition, out_capability, out_measurement);
        case LITRYN_AUTHORED_WRAPPER_STRIKE:
            return litryn_authored_strike_plan_create(allocator, request, out_plan, out_disposition,
                                                      out_capability, out_measurement);
        case LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT:
            return litryn_authored_superscript_plan_create(
                allocator, request, out_plan, out_disposition, out_capability, out_measurement);
        case LITRYN_AUTHORED_WRAPPER_SUBSCRIPT:
            return litryn_authored_subscript_plan_create(
                allocator, request, out_plan, out_disposition, out_capability, out_measurement);
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
}

#endif
