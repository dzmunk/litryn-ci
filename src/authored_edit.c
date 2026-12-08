#include "authored_edit.h"
#include "authored_edit_private.h"
#include "authored_edit_structure.h"
#include "authored_edit_text.h"

litryn_result litryn_authored_text_edit_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (request != NULL && request->target_kind == LITRYN_AUTHORED_EDIT_TEXT)
    {
        return litryn_edit_text_plan_create(allocator, request, out_plan, out_disposition,
                                            out_capability, out_measurement);
    }
    bool horizontal;
    litryn_result status;
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_edit_validate_text_request(request);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!litryn_edit_replacement_valid(request->replacement, request->replacement_length,
                                       &horizontal))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT,
                                       (litryn_authored_edit_measurement){0}, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    if (request->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START)
    {
        status = litryn_authored_paragraph_position_plan_create(
            allocator, request, false, out_plan, out_disposition, out_capability, out_measurement);
    }
    else if (request->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE)
    {
        status = litryn_edit_plan_blankline(allocator, request, false, out_plan, out_disposition,
                                            out_capability, out_measurement);
    }
    else
    {
        status = litryn_edit_plan_empty_body(allocator, request, horizontal, out_plan,
                                             out_disposition, out_capability, out_measurement);
    }
    return status;
}
