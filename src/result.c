#include "litryn/result.h"

const char *litryn_result_string(litryn_result result)
{
    switch (result)
    {
        case LITRYN_OK:
            return "success";
        case LITRYN_ERROR_INVALID_ARGUMENT:
            return "invalid argument";
        case LITRYN_ERROR_OUT_OF_MEMORY:
            return "out of memory";
        case LITRYN_ERROR_OVERFLOW:
            return "size overflow";
        case LITRYN_ERROR_LIMIT:
            return "limit reached";
        case LITRYN_ERROR_REVISION_MISMATCH:
            return "revision mismatch";
        case LITRYN_ERROR_RELATIONSHIP:
            return "relationship";
        default:
            return "unknown result";
    }
}
