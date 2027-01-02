#include "text_seam.h"
#include "utf8.h"
#include "utf8proc.h"

/* Where the stream starts in the kept text before an edit: at its last scalar that is no extender,
 * joiner or regional indicator. What stands before such a scalar decides no boundary after it
 * (UAX #29, GB9 to GB13). The text's own start where it holds none. */
static size_t stream_start(const unsigned char *text, size_t length)
{
    size_t end = length;
    while (end)
    {
        size_t at = end - 1;
        while (at && end - at < 4 && (text[at] & 0xC0u) == 0x80u)
        {
            --at;
        }
        if (litryn_utf8_scalar_at(text + at, end - at) != end - at)
        {
            break;
        }
        const utf8proc_property_t *const is =
            utf8proc_get_property((utf8proc_int32_t)litryn_utf8_scalar_of(text + at, end - at));
        if (is->boundclass != UTF8PROC_BOUNDCLASS_EXTEND &&
            is->boundclass != UTF8PROC_BOUNDCLASS_ZWJ &&
            is->boundclass != UTF8PROC_BOUNDCLASS_REGIONAL_INDICATOR &&
            is->indic_conjunct_break != UTF8PROC_INDIC_CONJUNCT_BREAK_LINKER &&
            is->indic_conjunct_break != UTF8PROC_INDIC_CONJUNCT_BREAK_EXTEND)
        {
            return at;
        }
        end = at;
    }
    return 0;
}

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
        for (size_t i = part ? 0 : stream_start(left, left_length);
             i < lengths[part] && utf8 && !done; ++i)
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
