#ifndef LITRYN_RESULT_H
#define LITRYN_RESULT_H

typedef enum litryn_result
{
    LITRYN_OK = 0,
    LITRYN_ERROR_INVALID_ARGUMENT,
    LITRYN_ERROR_OUT_OF_MEMORY,
    LITRYN_ERROR_OVERFLOW,
    LITRYN_ERROR_LIMIT,
    LITRYN_ERROR_REVISION_MISMATCH,
    LITRYN_ERROR_RELATIONSHIP /* The edit would overwrite a field that reads a shared value. */
} litryn_result;

/* Returns a borrowed, immutable, static-lifetime string, including for unknown codes. */
const char *litryn_result_string(litryn_result result);

#endif
