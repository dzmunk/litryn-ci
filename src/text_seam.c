#include "text_seam.h"
#include "utf8.h"
#include "utf8proc.h"

litryn_result litryn_text_seam(const unsigned char *left, size_t left_length,
                               const unsigned char *typed, size_t typed_length,
                               const unsigned char *right, size_t right_length, bool *out_apart,
                               size_t *out_joined)
{
    if ((!left && left_length) || (!typed && typed_length) || (!right && right_length) ||
        !out_apart || !out_joined)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *const parts[3] = {left, typed, right};
    const size_t lengths[3] = {left_length, typed_length, right_length};
    utf8proc_int32_t previous = 0;
    utf8proc_int32_t state = 0;
    bool have_previous = false;
    bool utf8 = true;
    bool apart = true;
    size_t joined = 0;
    for (size_t part = 0; part < 3 && utf8; ++part)
    {
        bool seam = have_previous && lengths[part];
        bool done = false;
        litryn_utf8_decoder decoder = {.valid = true};
        for (size_t i = 0; i < lengths[part] && utf8 && !done; ++i)
        {
            if (!litryn_utf8_decode_byte(&decoder, parts[part][i]))
            {
                utf8 = decoder.valid;
                continue;
            }
            utf8proc_int32_t scalar = (utf8proc_int32_t)litryn_utf8_decoded_scalar(&decoder);
            if (part == 1 && scalar == '\t')
            {
                scalar = ' ';
            }
            bool boundary = true;
            if (have_previous)
            {
                boundary = utf8proc_grapheme_break_stateful(previous, scalar, &state);
                apart = apart && (!seam || boundary);
            }
            previous = scalar;
            have_previous = true;
            /* The kept text after is read to its first boundary: the bytes before it continue
             * the grapheme the seam into it joins. */
            done = part == 2 && boundary;
            joined = part == 2 && !boundary ? i + 1 : joined;
            seam = false;
        }
        utf8 = utf8 && decoder.valid && decoder.have == 0;
    }
    *out_apart = utf8 && apart;
    *out_joined = utf8 ? joined : 0;
    return LITRYN_OK;
}
