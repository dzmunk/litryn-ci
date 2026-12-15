#include "justification_internal.h"

litryn_result litryn_justification_build(litryn_allocator allocator,
                                         const litryn_justification_request *request,
                                         litryn_justification_report *out)
{
    if (!request || !request->composition || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_compose_view view;
    litryn_result status = litryn_line_compose_get(request->composition, &view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_spacing_build_view(allocator, request, &view, out);
}
