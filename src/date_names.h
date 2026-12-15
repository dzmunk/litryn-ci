#ifndef LITRYN_DATE_NAMES_H
#define LITRYN_DATE_NAMES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Dates as \\today prints them (LANGUAGE "\\today"), a leaf: the document's `date:`, the date
 * given to the composition, and each language's long date and month names. */

/* A date is year * 10000 + month * 100 + day, Gregorian, years 1 to 9999; zero is none. */
bool litryn_date_valid(uint32_t date);

/* The date `text` spells, as `date:` writes it: "YYYY-MM-DD", a real day; zero when it is not. */
uint32_t litryn_date_read(const char *text, size_t length);

/* The date the given time falls on in UTC: what SOURCE_DATE_EPOCH names. Zero out of range. */
uint32_t litryn_date_of_epoch(int64_t seconds);

typedef struct litryn_date_language
{
    const char *tag;     /* Lowercase, as a text's `language:` is held. */
    const char *pattern; /* The long date: `{day}`, `{month}`, `{year}`, a brace written twice. */
    /* The twelve month names, each followed by `|`: as a date with its day writes them, and as
     * a month alone is named (they differ where a language declines a month's name). */
    const char *months, *alone;
} litryn_date_language;

extern const litryn_date_language litryn_date_languages[];
extern const size_t litryn_date_language_count;

typedef enum litryn_date_text_outcome
{
    LITRYN_DATE_TEXT_OK,
    /* The format names a placeholder there is none of, or leaves a brace unpaired. */
    LITRYN_DATE_TEXT_FORMAT,
    LITRYN_DATE_TEXT_ROOM /* The text is longer than the capacity. */
} litryn_date_text_outcome;

/* `date` written in the language `tag` (lowercase subtags; the closest language holding names,
 * dropping subtags from the end), by `format`, or by the language's long date when `format` is
 * NULL. A format holds `{day}`, `{day:nn}`, `{month}` (its name), `{month:nn}`, `{year}`, and
 * `{{` and `}}` for a brace; a month is named as a date with a day names it when the format holds
 * `{day}` or `{day:nn}`, and as a month alone otherwise. In a language holding no names the long
 * date is "YYYY-MM-DD" and `{month}` is its number. `*named` says whether the language held
 * names. The text is not NUL-terminated. */
litryn_date_text_outcome litryn_date_text(uint32_t date, const char *tag, size_t tag_length,
                                          const char *format, size_t format_length, char *out,
                                          size_t capacity, size_t *length, bool *named);

#endif
