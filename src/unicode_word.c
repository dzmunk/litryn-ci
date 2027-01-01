#include "unicode_word.h"
#include "utf8.h"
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

/* What joins a scalar to a space, as the table stores it (tools/generate_word_tables.py). */
enum
{
    JOINS_BEFORE = 1 << 11,
    JOINS_AFTER = 1 << 12
};

bool litryn_unicode_joins_before(const unsigned char *text, size_t length)
{
    const size_t scalar = litryn_utf8_scalar_at(text, length);
    litryn_unicode_word_work work = {0};
    return scalar > 1 && (property(litryn_utf8_scalar_of(text, scalar), &work) & JOINS_BEFORE);
}

bool litryn_unicode_joins_after(const unsigned char *text, size_t length)
{
    size_t scalar = length != 0;
    while (scalar < length && scalar < 4 && (text[length - scalar] & 0xc0u) == 0x80u)
    {
        ++scalar;
    }
    litryn_unicode_word_work work = {0};
    return scalar > 1 && litryn_utf8_scalar_at(text + (length - scalar), scalar) == scalar &&
           (property(litryn_utf8_scalar_of(text + (length - scalar), scalar), &work) & JOINS_AFTER);
}

/* The properties of the scalar before *at, which becomes its first byte's offset. */
static unsigned before(const unsigned char *text, size_t *at, litryn_unicode_word_work *work)
{
    const size_t end = *at;
    do
    {
        --*at;
    } while (*at && (text[*at] & 0xc0u) == 0x80u);
    size_t start = *at;
    return next(text, end, &start, work);
}

/* Whether no rule reads over the place between b and c: it is a boundary, whatever stands before b
 * and after c, and b tells the edges after it no more than another such scalar. */
static bool apart(unsigned b, unsigned c)
{
    return (b == OTHER || b == WSPACE || newline(b)) && !ignore(c) &&
           !(b == WSPACE && c == WSPACE) && !(b == CR && c == LF);
}

/* The last place apart before `at`, or the text's start. */
static size_t apart_before(const unsigned char *text, size_t at, litryn_unicode_word_work *work)
{
    if (!at)
    {
        return 0;
    }
    unsigned c = before(text, &at, work) & 31u;
    while (at)
    {
        size_t start = at;
        const unsigned b = before(text, &start, work) & 31u;
        if (apart(b, c))
        {
            break;
        }
        at = start;
        c = b;
    }
    return at;
}

void litryn_unicode_word_around(const unsigned char *text, size_t length, size_t *from, size_t *to,
                                litryn_unicode_word_work *work)
{
    *from = apart_before(text, *from, work);
    if (*to == length)
    {
        return;
    }
    unsigned b = next(text, length, to, work) & 31u;
    while (*to < length)
    {
        size_t end = *to;
        const unsigned c = next(text, length, &end, work) & 31u;
        if (apart(b, c))
        {
            break;
        }
        *to = end;
        b = c;
    }
}

/* The offsets asked for and what they take. */
typedef struct edge_window
{
    unsigned char *edges;
    size_t from, to;
} edge_window;

static void edge_set(const edge_window *w, size_t at, unsigned bits)
{
    if (at >= w->from && at <= w->to)
    {
        w->edges[at - w->from] |= (unsigned char)bits;
    }
}

litryn_result litryn_unicode_word_classify(const unsigned char *text, size_t length, size_t from,
                                           size_t to, unsigned char *edges, size_t visit_limit,
                                           litryn_unicode_word_work *work)
{
    if ((!text && length) || !edges || !work || from > to || to > length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memset(edges, 0, to - from + 1);
    const edge_window w = {edges, from, to};
    const size_t first = apart_before(text, from, work);
    size_t at = first;
    size_t look = 0;
    size_t segment = first;
    unsigned following = OTHER;
    unsigned a = OTHER;
    unsigned b = OTHER;
    unsigned raw = OTHER;
    bool odd_ri = false;
    bool token = false;
    /* Past the last offset the word that starts there is still to be told. */
    while (at < length && segment <= to)
    {
        if (work->visits > visit_limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t start = at;
        unsigned value = next(text, length, &at, work);
        unsigned c = value & 31u;
        if (!ignore(c))
        {
            if (look <= at)
            {
                look = at;
                following = OTHER;
                while (look < length)
                {
                    following = next(text, length, &look, work) & 31u;
                    if (!ignore(following))
                    {
                        break;
                    }
                    following = OTHER;
                }
            }
        }
        bool split = start == first || boundary(a, b, raw, value, following, odd_ri);
        if (split)
        {
            edge_set(&w, start, LITRYN_WORD_BOUNDARY);
            ++work->boundaries;
            if (token)
            {
                edge_set(&w, segment, LITRYN_WORD_START);
                edge_set(&w, start, LITRYN_WORD_END);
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
        else if (start == first || newline(raw))
        {
            a = OTHER;
            b = OTHER;
            odd_ri = false;
        }
        raw = c;
    }
    if (segment <= to)
    {
        edge_set(&w, length, LITRYN_WORD_BOUNDARY);
        ++work->boundaries;
        if (token)
        {
            edge_set(&w, segment, LITRYN_WORD_START);
            edge_set(&w, length, LITRYN_WORD_END);
        }
    }
    return work->visits > visit_limit ? LITRYN_ERROR_LIMIT : LITRYN_OK;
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

/* Whether p is OLetter, Upper, Lower, ParaSep, ATerm or STerm. */
static bool scan_ends(unsigned p)
{
    return p == S_LOWER || p == S_OLETTER || p == S_UPPER || paragraph_separator(p) ||
           terminator(p);
}

/* SB8: from `at`, the first scalar that is one of those (scan_ends) is Lower. *end is set to that
 * scalar's offset (or length): every position up to it answers the same, so a tail's spaces reuse
 * one scan and the scans stay linear. */
static bool lower_follows(const unsigned char *text, size_t length, size_t at, size_t *end,
                          litryn_unicode_word_work *work)
{
    while (at < length)
    {
        const size_t start = at;
        const unsigned p = sentence(next(text, length, &at, work));
        if (scan_ends(p))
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

/* Whether the state after p tells nothing of what was before it: no term's tail goes on over it. */
static bool ordinary(unsigned p)
{
    return !paragraph_separator(p) && !terminator(p) && p != S_CLOSE && p != S_SP &&
           p != S_EXTEND && p != S_FORMAT;
}

void litryn_unicode_sentence_around(const unsigned char *text, size_t length, size_t *from,
                                    size_t *to, litryn_unicode_word_work *work)
{
    /* No scan for a lower-case letter (SB8) goes on over one of those that end it. */
    while (*from)
    {
        size_t start = *from;
        if (scan_ends(sentence(before(text, &start, work))))
        {
            break;
        }
        *from = start;
    }
    while (*to < length)
    {
        size_t end = *to;
        if (ordinary(sentence(next(text, length, &end, work))))
        {
            break;
        }
        *to = end;
    }
}

litryn_result litryn_unicode_sentence_classify(const unsigned char *text, size_t length,
                                               size_t from, size_t to, unsigned char *edges,
                                               size_t visit_limit, litryn_unicode_word_work *work)
{
    if ((!text && length) || !edges || !work || from > to || to > length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memset(edges, 0, to - from + 1);
    const edge_window w = {edges, from, to};
    size_t first = from;
    bool found = false;
    while (first && !found)
    {
        found = ordinary(sentence(before(text, &first, work)));
    }
    sentence_state state = {.previous = S_OTHER};
    unsigned raw = S_OTHER;
    size_t at = first;
    while (at < length && at <= to)
    {
        if (work->visits > visit_limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t start = at;
        const unsigned c = sentence(next(text, length, &at, work));
        bool split = false;
        bool significant = true;
        if (start == first)
        {
            /* SB1: the text's start is a boundary, and what stands there is significant (SB5's X).
             * What an ordinary scalar further on starts, it starts alike. */
            split = !start;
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
            split = sentence_break(&state, c, text, length, start, work);
        }
        if (split)
        {
            edge_set(&w, start, LITRYN_SENTENCE_BOUNDARY);
            ++work->boundaries;
        }
        if (significant)
        {
            sentence_step(&state, c);
        }
        raw = c;
    }
    if (to == length)
    {
        edge_set(&w, length, LITRYN_SENTENCE_BOUNDARY); /* SB2 */
        ++work->boundaries;
    }
    return work->visits > visit_limit ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}
