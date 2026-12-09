#include "unicode_word.h"
#include "utf8.h"
#include <stdint.h>
#include <string.h>

#include "unicode_word_data.h"

enum
{
    OTHER,
    CR,
    LF,
    NEWLINE,
    EXTEND,
    ZWJ,
    RI,
    FORMAT,
    KATAKANA,
    HEBREW,
    ALETTER,
    SINGLE,
    DOUBLE,
    MIDNUMLET,
    MIDLETTER,
    MIDNUM,
    NUMERIC,
    EXTENDNUMLET,
    WSPACE
};

static unsigned property(litryn_u32 scalar, litryn_unicode_word_work *work)
{
    size_t lo = 0;
    size_t hi = litryn_unicode_word_property_count;
    while (lo < hi)
    {
        ++work->visits;
        size_t mid = lo + (hi - lo) / 2;
        if (litryn_unicode_word_properties[mid].last < scalar)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < litryn_unicode_word_property_count &&
                   litryn_unicode_word_properties[lo].first <= scalar
               ? litryn_unicode_word_properties[lo].value
               : OTHER;
}

static unsigned next(const unsigned char *text, size_t length, size_t *at,
                     litryn_unicode_word_work *work)
{
    litryn_utf8_decoder decoder = {.valid = true};
    do
    {
        ++work->bytes;
        ++work->visits;
        (void)litryn_utf8_decode_byte(&decoder, text[(*at)++]);
    } while (decoder.have && *at < length);
    ++work->scalars;
    return property(litryn_utf8_decoded_scalar(&decoder), work);
}

static bool ignore(unsigned p)
{
    return p == EXTEND || p == FORMAT || p == ZWJ;
}

static bool newline(unsigned p)
{
    return p == CR || p == LF || p == NEWLINE;
}

static bool letter(unsigned p)
{
    return p == ALETTER || p == HEBREW;
}

static bool mid_letter(unsigned p)
{
    return p == MIDLETTER || p == MIDNUMLET || p == SINGLE;
}

static bool mid_number(unsigned p)
{
    return p == MIDNUM || p == MIDNUMLET || p == SINGLE;
}

static bool extender(unsigned p)
{
    return letter(p) || p == NUMERIC || p == KATAKANA || p == EXTENDNUMLET;
}

/* WB3..WB999 in normative order. a/b are preceding significant properties;
 * raw is the immediately preceding scalar, c current, d next significant. */
static bool boundary(unsigned a, unsigned b, unsigned raw, unsigned value, unsigned d, bool odd_ri)
{
    unsigned c = value & 31u;
    if (raw == CR && c == LF)
    {
        return false;
    }
    if (newline(raw) || newline(c))
    {
        return true;
    }
    if (raw == ZWJ && (value & 32u))
    {
        return false;
    }
    if (raw == WSPACE && c == WSPACE)
    {
        return false;
    }
    if (ignore(c))
    {
        return false;
    }
    if ((letter(b) && letter(c)) || (letter(b) && mid_letter(c) && letter(d)) ||
        (letter(a) && mid_letter(b) && letter(c)) || (b == HEBREW && c == SINGLE) ||
        (b == HEBREW && c == DOUBLE && d == HEBREW) ||
        (a == HEBREW && b == DOUBLE && c == HEBREW) || (b == NUMERIC && c == NUMERIC) ||
        (letter(b) && c == NUMERIC) || (b == NUMERIC && letter(c)) ||
        (a == NUMERIC && mid_number(b) && c == NUMERIC) ||
        (b == NUMERIC && mid_number(c) && d == NUMERIC) || (b == KATAKANA && c == KATAKANA) ||
        (extender(b) && c == EXTENDNUMLET) || (b == EXTENDNUMLET && extender(c)) ||
        (b == RI && c == RI && odd_ri))
    {
        return false;
    }
    return true;
}

bool litryn_unicode_word_valid(const unsigned char *text, size_t length, size_t *visits)
{
    if (!text && length)
    {
        return false;
    }
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        (void)litryn_utf8_decode_byte(&decoder, text[i]);
        if (!decoder.valid)
        {
            *visits += i + 1;
            return false;
        }
    }
    *visits += length;
    return !decoder.have;
}

litryn_result litryn_unicode_word_classify(const unsigned char *text, size_t length,
                                           unsigned char *edges, size_t capacity, size_t byte_limit,
                                           size_t visit_limit, litryn_unicode_word_work *out)
{
    if ((!text && length) || !edges || !out || !byte_limit || !visit_limit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > byte_limit || length == SIZE_MAX || capacity <= length ||
        length + 1 > visit_limit / 96)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_unicode_word_work work = {0};
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        ++work.bytes;
        ++work.visits;
        (void)litryn_utf8_decode_byte(&decoder, text[i]);
        if (!decoder.valid)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (decoder.have)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memset(edges, 0, length + 1);
    size_t at = 0;
    size_t look = 0;
    size_t segment = 0;
    unsigned following = OTHER;
    unsigned a = OTHER;
    unsigned b = OTHER;
    unsigned raw = OTHER;
    bool odd_ri = false;
    bool token = false;
    while (at < length)
    {
        size_t start = at;
        unsigned value = next(text, length, &at, &work);
        unsigned c = value & 31u;
        if (!ignore(c))
        {
            if (look <= at)
            {
                look = at;
                following = OTHER;
                while (look < length)
                {
                    following = next(text, length, &look, &work) & 31u;
                    if (!ignore(following))
                    {
                        break;
                    }
                    following = OTHER;
                }
            }
        }
        bool split = !start || boundary(a, b, raw, value, following, odd_ri);
        if (split)
        {
            edges[start] |= LITRYN_WORD_BOUNDARY;
            ++work.boundaries;
            if (token)
            {
                edges[segment] |= LITRYN_WORD_START;
                edges[start] |= LITRYN_WORD_END;
            }
            segment = start;
            token = false;
        }
        token = token || !(value & 64u);
        if (!ignore(c))
        {
            a = b;
            b = c;
            odd_ri = c == RI && !odd_ri;
        }
        else if (!start || newline(raw))
        {
            a = OTHER;
            b = OTHER;
            odd_ri = false;
        }
        raw = c;
    }
    edges[length] |= LITRYN_WORD_BOUNDARY;
    ++work.boundaries;
    if (token)
    {
        edges[segment] |= LITRYN_WORD_START;
        edges[length] |= LITRYN_WORD_END;
    }
    *out = work;
    return LITRYN_OK;
}
