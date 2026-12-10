#include "counter_format.h"
#include <stdio.h>
#include <string.h>

bool litryn_counter_text(unsigned style, unsigned value, char *out, size_t capacity)
{
    size_t length = 0;
    switch (style)
    {
        case LITRYN_COUNTER_NONE:
            break;
        case LITRYN_COUNTER_ROMAN:
        case LITRYN_COUNTER_UPPER_ROMAN:
        {
            static const unsigned values[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
            static const char *const lower[] = {"m",  "cm", "d",  "cd", "c",  "xc", "l",
                                                "xl", "x",  "ix", "v",  "iv", "i"};
            unsigned rest = value;
            for (size_t k = 0; k < 13; ++k)
            {
                for (; rest >= values[k]; rest -= values[k])
                {
                    for (const char *letter = lower[k]; *letter; ++letter)
                    {
                        if (length + 1 >= capacity)
                        {
                            return false;
                        }
                        out[length++] =
                            style == LITRYN_COUNTER_ROMAN ? *letter : (char)(*letter - 'a' + 'A');
                    }
                }
            }
            break;
        }
        case LITRYN_COUNTER_ALPHA:
        case LITRYN_COUNTER_UPPER_ALPHA:
        case LITRYN_COUNTER_SYMBOLS:
        {
            if (!value)
            {
                return false;
            }
            static const char *const symbols[] = {"*",        "\xe2\x80\xa0", "\xe2\x80\xa1",
                                                  "\xc2\xa7", "\xe2\x80\x96", "\xc2\xb6"};
            const bool symbol = style == LITRYN_COUNTER_SYMBOLS;
            const unsigned base = symbol ? 6u : 26u;
            const unsigned which = (value - 1) % base, times = (value - 1) / base + 1;
            const char letter[2] = {
                (char)((style == LITRYN_COUNTER_ALPHA ? 'a' : 'A') + (int)which), 0};
            const char *unit = symbol ? symbols[which] : letter;
            const size_t step = strlen(unit);
            if ((size_t)times * step >= capacity)
            {
                return false;
            }
            for (unsigned t = 0; t < times; ++t, length += step)
            {
                memcpy(out + length, unit, step);
            }
            break;
        }
        default:
        {
            const int n = snprintf(out, capacity, "%u", value);
            if (n < 0 || (size_t)n >= capacity)
            {
                return false;
            }
            length = (size_t)n;
            break;
        }
    }
    out[length] = 0;
    return true;
}

size_t litryn_counter_capacity(unsigned style, unsigned value)
{
    return style == LITRYN_COUNTER_ROMAN || style == LITRYN_COUNTER_UPPER_ROMAN
               ? value / 1000u + 16u
           : style == LITRYN_COUNTER_ALPHA || style == LITRYN_COUNTER_UPPER_ALPHA
               ? (size_t)value / 26u + 2u
           : style == LITRYN_COUNTER_SYMBOLS ? 3u * ((size_t)value / 6u + 1u) + 1u
                                             : 16u;
}

size_t litryn_counter_placeholder(const char *bytes, size_t length, size_t at, char *what,
                                  unsigned char *style)
{
    static const char marks[] = "iIaA*";
    static const unsigned char styles[] = {LITRYN_COUNTER_ROMAN, LITRYN_COUNTER_UPPER_ROMAN,
                                           LITRYN_COUNTER_ALPHA, LITRYN_COUNTER_UPPER_ALPHA,
                                           LITRYN_COUNTER_SYMBOLS};
    const size_t rest = length - at;
    *style = LITRYN_COUNTER_ARABIC;
    if (rest >= 2 && (bytes[at] == '{' || bytes[at] == '}') && bytes[at + 1] == bytes[at])
    {
        *what = bytes[at];
        return 2;
    }
    if (bytes[at] != '{')
    {
        return 0;
    }
    if (rest >= 5 && !memcmp(bytes + at, "{tab}", 5))
    {
        *what = 't';
        return 5;
    }
    if (rest >= 3 && bytes[at + 2] == '}' &&
        (bytes[at + 1] == 'n' || bytes[at + 1] == 'p' ||
         (bytes[at + 1] >= '1' && bytes[at + 1] <= '6')))
    {
        *what = bytes[at + 1];
        return 3;
    }
    const char *mark = rest >= 5 && bytes[at + 1] == 'n' && bytes[at + 2] == ':' && bytes[at + 3] &&
                               bytes[at + 4] == '}'
                           ? strchr(marks, bytes[at + 3])
                           : NULL;
    if (mark)
    {
        *what = 'n';
        *style = styles[mark - marks];
        return 5;
    }
    return 0;
}

size_t litryn_counter_format_fault(const char *bytes, size_t length, unsigned takes, size_t *fault)
{
    for (size_t at = 0; at < length;)
    {
        *fault = 1;
        if ((unsigned char)bytes[at] < 0x20 || bytes[at] == 0x7f)
        {
            return at;
        }
        if (bytes[at] != '{' && bytes[at] != '}')
        {
            ++at;
            continue;
        }
        char what = 0;
        unsigned char style = 0;
        const size_t used = litryn_counter_placeholder(bytes, length, at, &what, &style);
        const bool taken =
            used && (what == 'n' || what == '{' || what == '}' ||
                     (what == 't' && (takes & LITRYN_COUNTER_TAKES_TAB)) ||
                     (what == 'p' && (takes & LITRYN_COUNTER_TAKES_PARENT)) ||
                     (what >= '1' && what <= '6' && (takes & LITRYN_COUNTER_TAKES_HEADINGS)));
        if (!taken)
        {
            /* A `{` to the `}` that closes it, before any other brace, or to the end. */
            size_t end = at + 1;
            while (bytes[at] == '{' && end < length && bytes[end] != '{' && bytes[end] != '}' &&
                   (unsigned char)bytes[end] >= 0x20)
            {
                ++end;
            }
            *fault = (end < length && bytes[end] == '}' ? end + 1 : end) - at;
            return at;
        }
        at += used;
    }
    *fault = 0;
    return length;
}

bool litryn_counter_separator_valid(const char *bytes, size_t length)
{
    for (size_t at = 0; at < length; ++at)
    {
        if ((unsigned char)bytes[at] < 0x20 || bytes[at] == 0x7f)
        {
            return false;
        }
    }
    return length <= LITRYN_COUNTER_SEPARATOR_MAX;
}

unsigned char litryn_counter_page_format(const char *bytes, size_t length, char *prefix,
                                         size_t *prefix_length, size_t *fault, size_t *fault_length)
{
    *prefix_length = 0;
    size_t at = litryn_counter_format_fault(bytes, length, 0, fault_length);
    for (size_t k = 0; k < at;)
    {
        char what = 0;
        unsigned char style = 0;
        const size_t used = litryn_counter_placeholder(bytes, length, k, &what, &style);
        if (used && what == 'n')
        {
            /* The number stands last: text after it is the format's fault. */
            if (k + used < length)
            {
                *fault = k + used;
                *fault_length = length - *fault;
                return LITRYN_COUNTER_UNSET;
            }
            return style;
        }
        if (prefix)
        {
            prefix[*prefix_length] = used ? what : bytes[k];
        }
        ++*prefix_length;
        k += used ? used : 1;
    }
    /* No number: the fault is the end, or the first one found. */
    *fault = at;
    *fault_length = at < length ? *fault_length : 0;
    return LITRYN_COUNTER_UNSET;
}

bool litryn_semantic_numbering_read(const char *bytes, size_t length, bool string,
                                    litryn_semantic_numbering *out)
{
    static const char *const names[] = {"arabic",      "roman",   "upper-roman", "alpha",
                                        "upper-alpha", "symbols", "none"};
    *out = (litryn_semantic_numbering){0};
    if (!string)
    {
        for (unsigned k = 0; k < 7; ++k)
        {
            if (strlen(names[k]) == length && !memcmp(names[k], bytes, length))
            {
                out->style = (unsigned char)(LITRYN_COUNTER_ARABIC + k);
                return true;
            }
        }
        return false;
    }
    if (!length)
    {
        return false;
    }
    out->style = LITRYN_COUNTER_ARABIC;
    size_t fault = 0;
    if (litryn_counter_format_fault(bytes, length, LITRYN_COUNTER_TAKES_LIST, &fault) < length)
    {
        return false;
    }
    for (size_t at = 0; at < length;)
    {
        char what = 0;
        unsigned char style = 0;
        const size_t used = litryn_counter_placeholder(bytes, length, at, &what, &style);
        out->style = used && what == 'n' ? style : out->style;
        at += used ? used : 1;
    }
    out->format = bytes;
    out->length = length;
    return true;
}
