#ifndef LITRYN_STORY_SOURCE_H
#define LITRYN_STORY_SOURCE_H
/* A document's text belongs to a \\paginate; this writes that wrapper. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* Paginate fields for a text area exactly the size of its paper. */
#define STORY_FLOW_BODY(width, height) "width:" width ",height:" height ",margin:0in"

/* Bytes of the leading root records of a test's text: a \style, \document, \command or \lua
 * record that a blank line separates from what follows, repeated (a \style and the \document
 * naming it share their lines). A record with no blank line after it is the whole text. */
static size_t story_root_prefix(const char *text)
{
    size_t at = 0;
    while (!strncmp(text + at, "\\style(", 7) || !strncmp(text + at, "\\document(", 10) ||
           !strncmp(text + at, "\\command(", 9) || !strncmp(text + at, "\\lua{", 5))
    {
        const char *gap = strstr(text + at, "\n\n");
        if (!gap)
        {
            return strlen(text);
        }
        at = (size_t)(gap - text) + 2;
    }
    return at;
}

/* `text` with its leading root records first, the rest as the text of `\\paginate(s)` with
 * `fields` (NULL or "" for the language defaults). */
static bool story_source(char *out, size_t capacity, const char *text, const char *fields)
{
    const size_t prefix = story_root_prefix(text);
    const int n = snprintf(out, capacity, "%.*s\\paginate(s%s%s){%s}\n", (int)prefix, text,
                           fields && *fields ? "," : "", fields ? fields : "", text + prefix);
    CHECK(n > 0 && (size_t)n < capacity);
    return true;
}
#endif
