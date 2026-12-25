#include "date_names.h"
#include <string.h>

static bool leap(uint32_t year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static uint32_t days_in(uint32_t year, uint32_t month)
{
    static const unsigned char days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && leap(year) ? 29 : days[month - 1];
}

bool litryn_date_valid(uint32_t date)
{
    const uint32_t year = date / 10000, month = date / 100 % 100, day = date % 100;
    return year >= 1 && year <= 9999 && month >= 1 && month <= 12 && day >= 1 &&
           day <= days_in(year, month);
}

uint32_t litryn_date_read(const char *text, size_t length)
{
    if (!text || length != 10 || text[4] != '-' || text[7] != '-')
    {
        return 0;
    }
    uint32_t date = 0;
    for (size_t i = 0; i < 10; ++i)
    {
        if (i == 4 || i == 7)
        {
            continue;
        }
        if (text[i] < '0' || text[i] > '9')
        {
            return 0;
        }
        date = date * 10 + (uint32_t)(text[i] - '0');
    }
    return litryn_date_valid(date) ? date : 0;
}

uint32_t litryn_date_of_epoch(int64_t seconds)
{
    /* Days from 1970-01-01 to the civil date (H. Hinnant's days-from-civil inverse). */
    if (seconds < 0 || seconds > INT64_C(253402300799))
    {
        return 0;
    }
    const int64_t z = seconds / 86400 + 719468;
    const int64_t era = z / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = yoe + era * 400 + (month <= 2);
    return (uint32_t)(year * 10000 + month * 100 + day);
}

/* The language holding names closest to `tag`: itself, then with its last subtag dropped,
 * until one is found; NULL when none is. A language another code names is read by the code the
 * names are held under: `sh` is Serbian, `no` Norwegian Bokmål, `kmr` Kurmanji. */
static const litryn_date_language *language_of(const char *tag, size_t length)
{
    static const char *const aliases[][2] = {{"sh", "sr"}, {"no", "nb"}, {"kmr", "ku"},
                                             {"iw", "he"}, {"in", "id"}, {"tl", "fil"}};
    char spelled[64];
    size_t first = 0;
    while (tag && first < length && tag[first] != '-')
    {
        ++first;
    }
    for (size_t i = 0; tag && i < sizeof(aliases) / sizeof(aliases[0]); ++i)
    {
        const size_t from = strlen(aliases[i][0]), to = strlen(aliases[i][1]);
        if (first == from && !memcmp(tag, aliases[i][0], from) &&
            length - from + to <= sizeof(spelled))
        {
            memcpy(spelled, aliases[i][1], to);
            memcpy(spelled + to, tag + from, length - from);
            tag = spelled;
            length = length - from + to;
            break;
        }
    }
    while (tag && length)
    {
        for (size_t i = 0; i < litryn_date_language_count; ++i)
        {
            const char *held = litryn_date_languages[i].tag;
            if (strlen(held) == length && !memcmp(held, tag, length))
            {
                return &litryn_date_languages[i];
            }
        }
        while (length && tag[length - 1] != '-')
        {
            --length;
        }
        length -= length != 0;
    }
    return NULL;
}

typedef struct writer
{
    char *out;
    size_t capacity, length;
    bool full;
} writer;

static void put(writer *w, const char *bytes, size_t length)
{
    if (length > w->capacity - w->length)
    {
        w->full = true;
        return;
    }
    memcpy(w->out + w->length, bytes, length);
    w->length += length;
}

/* `value` in decimal, at least `digits` long. */
static void number(writer *w, uint32_t value, size_t digits)
{
    char text[10];
    size_t n = 0;
    do
    {
        text[sizeof(text) - ++n] = (char)('0' + value % 10);
        value /= 10;
    } while (value || n < digits);
    put(w, text + sizeof(text) - n, n);
}

/* The `month`th name in a `|`-ended list. */
static void month_name(writer *w, const char *names, uint32_t month)
{
    for (uint32_t i = 1; i < month; ++i)
    {
        names = strchr(names, '|') + 1;
    }
    put(w, names, (size_t)(strchr(names, '|') - names));
}

static bool placeholder(const char *at, size_t length, const char *name)
{
    return strlen(name) == length && !memcmp(at, name, length);
}

litryn_date_text_outcome litryn_date_text(uint32_t date, const char *tag, size_t tag_length,
                                          const char *format, size_t format_length, char *out,
                                          size_t capacity, size_t *length, bool *named)
{
    const litryn_date_language *language = language_of(tag, tag_length);
    *named = language != NULL;
    if (!format)
    {
        format = language ? language->pattern : "{year}-{month:nn}-{day:nn}";
        format_length = strlen(format);
    }
    bool with_day = false;
    for (size_t i = 0; i + 4 < format_length; ++i)
    {
        with_day |= !memcmp(format + i, "{day", 4) && (i == 0 || format[i - 1] != '{');
    }
    const uint32_t year = date / 10000, month = date / 100 % 100, day = date % 100;
    writer w = {.out = out, .capacity = capacity};
    for (size_t i = 0; i < format_length;)
    {
        const char c = format[i];
        if ((c == '{' || c == '}') && i + 1 < format_length && format[i + 1] == c)
        {
            put(&w, &c, 1);
            i += 2;
            continue;
        }
        if (c == '}')
        {
            return LITRYN_DATE_TEXT_FORMAT;
        }
        if (c != '{')
        {
            put(&w, &c, 1);
            ++i;
            continue;
        }
        const char *close = memchr(format + i, '}', format_length - i);
        if (!close)
        {
            return LITRYN_DATE_TEXT_FORMAT;
        }
        const char *name = format + i + 1;
        const size_t n = (size_t)(close - name);
        if (placeholder(name, n, "day") || placeholder(name, n, "day:nn"))
        {
            number(&w, day, n == 3 ? 1 : 2);
        }
        else if (placeholder(name, n, "month:nn") || (placeholder(name, n, "month") && !language))
        {
            number(&w, month, n == 5 ? 1 : 2);
        }
        else if (placeholder(name, n, "month"))
        {
            month_name(&w, with_day ? language->months : language->alone, month);
        }
        else if (placeholder(name, n, "year"))
        {
            number(&w, year, 1);
        }
        else
        {
            return LITRYN_DATE_TEXT_FORMAT;
        }
        i = (size_t)(close - format) + 1;
    }
    *length = w.length;
    return w.full ? LITRYN_DATE_TEXT_ROOM : LITRYN_DATE_TEXT_OK;
}
