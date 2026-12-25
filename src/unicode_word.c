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

size_t litryn_unicode_word_typed(const unsigned char *text, size_t length, bool *letter)
{
    if (!text || !letter)
    {
        return 0;
    }
    litryn_utf8_decoder decoder = {.valid = true};
    size_t at = 0;
    bool complete = false;
    while (!complete && at < length && decoder.valid)
    {
        complete = litryn_utf8_decode_byte(&decoder, text[at++]);
    }
    if (!complete)
    {
        return 0;
    }
    const litryn_u32 c = litryn_utf8_decoded_scalar(&decoder);
    litryn_unicode_word_work work = {0};
    const unsigned p = property(c, &work) & 31u;
    if (p == OTHER)
    {
        *letter = c >= 0xc0u && c != 0xd7u && c != 0xf7u && !(c >= 0x2000u && c <= 0x2bffu) &&
                  !(c >= 0x2e00u && c <= 0x2e7fu) && !(c >= 0x3000u && c <= 0x303fu) &&
                  !(c >= 0xfe10u && c <= 0xfe1fu) && !(c >= 0xfe30u && c <= 0xfe6fu) &&
                  !(c >= 0xff00u && c <= 0xff0fu) && !(c >= 0xff1au && c <= 0xff20u) &&
                  !(c >= 0xff3bu && c <= 0xff40u) && !(c >= 0xff5bu && c <= 0xff65u);
    }
    else
    {
        *letter = extender(p) || ignore(p) || p == RI;
    }
    return at;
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

/* Sentence_Break values as the table stores them (tools/generate_word_tables.py). */
enum
{
    S_OTHER,
    S_CR,
    S_LF,
    S_EXTEND,
    S_SEP,
    S_FORMAT,
    S_SP,
    S_LOWER,
    S_UPPER,
    S_OLETTER,
    S_NUMERIC,
    S_ATERM,
    S_SCONTINUE,
    S_STERM,
    S_CLOSE
};

static unsigned sentence(unsigned value)
{
    return (value >> 7) & 15u;
}

static bool paragraph_separator(unsigned p)
{
    return p == S_SEP || p == S_CR || p == S_LF;
}

static bool terminator(unsigned p)
{
    return p == S_ATERM || p == S_STERM;
}

/* SB8: from `at`, the first scalar that is OLetter, Upper, Lower, ParaSep, ATerm or STerm is
 * Lower. *end is set to that scalar's offset (or length): every position up to it answers the
 * same, so a tail's spaces reuse one scan and the scans stay linear. */
static bool lower_follows(const unsigned char *text, size_t length, size_t at, size_t *end,
                          litryn_unicode_word_work *work)
{
    while (at < length)
    {
        const size_t start = at;
        const unsigned p = sentence(next(text, length, &at, work));
        if (p == S_LOWER || p == S_OLETTER || p == S_UPPER || paragraph_separator(p) ||
            terminator(p))
        {
            *end = start;
            return p == S_LOWER;
        }
    }
    *end = length;
    return false;
}

/* The state after the significant scalars so far: the SATerm Close* Sp* tail they end in, if
 * any (term, and phase 0 at the term, 1 in Close*, 2 in Sp*), and the scalar before that term. */
typedef struct sentence_state
{
    unsigned previous, term, phase, before_term;
    /* The last SB8 scan: positions in [scan_from, scan_to] answer `lower`. */
    size_t scan_from, scan_to;
    bool scanned, lower;
} sentence_state;

/* SB6..SB998 before the significant scalar c, which starts at `at`. */
static bool sentence_break(sentence_state *s, unsigned c, const unsigned char *text, size_t length,
                           size_t at, litryn_unicode_word_work *work)
{
    if (s->previous == S_ATERM && c == S_NUMERIC)
    {
        return false; /* SB6 */
    }
    if (s->previous == S_ATERM && c == S_UPPER &&
        (s->before_term == S_UPPER || s->before_term == S_LOWER))
    {
        return false; /* SB7 */
    }
    if (!s->term)
    {
        return false; /* SB998 */
    }
    if (s->term == S_ATERM)
    {
        if (!s->scanned || at < s->scan_from || at > s->scan_to)
        {
            s->scanned = true;
            s->scan_from = at;
            s->lower = lower_follows(text, length, at, &s->scan_to, work);
        }
        if (s->lower)
        {
            return false; /* SB8 */
        }
    }
    if (c == S_SCONTINUE || terminator(c))
    {
        return false; /* SB8a */
    }
    if (s->phase <= 1 && (c == S_CLOSE || c == S_SP || paragraph_separator(c)))
    {
        return false; /* SB9 */
    }
    if (c == S_SP || paragraph_separator(c))
    {
        return false; /* SB10 */
    }
    return true; /* SB11 */
}

static void sentence_step(sentence_state *s, unsigned c)
{
    if (terminator(c))
    {
        s->before_term = s->previous;
        s->term = c;
        s->phase = 0;
    }
    else if (s->term && c == S_CLOSE && s->phase <= 1)
    {
        s->phase = 1;
    }
    else if (s->term && c == S_SP)
    {
        s->phase = 2;
    }
    else
    {
        s->term = 0;
    }
    s->previous = c;
}

litryn_result litryn_unicode_sentence_classify(const unsigned char *text, size_t length,
                                               unsigned char *edges, size_t capacity,
                                               size_t byte_limit, size_t visit_limit,
                                               litryn_unicode_word_work *out)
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
    size_t visits = 0;
    if (!litryn_unicode_word_valid(text, length, &visits))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    work.bytes = visits;
    work.visits = visits;
    for (size_t i = 0; i <= length; ++i)
    {
        edges[i] &= (unsigned char)~LITRYN_SENTENCE_BOUNDARY;
    }
    edges[0] |= LITRYN_SENTENCE_BOUNDARY;
    edges[length] |= LITRYN_SENTENCE_BOUNDARY;
    work.boundaries = 2;
    sentence_state state = {.previous = S_OTHER};
    unsigned raw = S_OTHER;
    size_t at = 0;
    while (at < length)
    {
        const size_t start = at;
        const unsigned c = sentence(next(text, length, &at, &work));
        bool split = false;
        bool significant = true;
        if (!start)
        {
            /* SB1: the start is a boundary, and what stands there is significant (SB5's X). */
        }
        else if (raw == S_CR && c == S_LF)
        {
            /* SB3 */
        }
        else if (paragraph_separator(raw))
        {
            split = true; /* SB4 */
        }
        else if (c == S_EXTEND || c == S_FORMAT)
        {
            significant = false; /* SB5 */
        }
        else
        {
            split = sentence_break(&state, c, text, length, start, &work);
        }
        if (split && start)
        {
            edges[start] |= LITRYN_SENTENCE_BOUNDARY;
            ++work.boundaries;
        }
        if (significant)
        {
            sentence_step(&state, c);
        }
        raw = c;
    }
    *out = work;
    return LITRYN_OK;
}
