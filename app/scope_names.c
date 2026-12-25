#include "scope_names.h"
#include "command_names.h"
#include "command_options.h"
#include "publishing.h"
#include "semantic_index.h"
#include "value_matrix.h"
#include <stdio.h>
#include <string.h>

litryn_scope_kind litryn_scope_kind_of(unsigned code)
{
    const unsigned hint = code - LITRYN_PUBLISHING_HINT_PROBLEM_BASE;
    return code == 2000u + LITRYN_SEMANTIC_UNKNOWN_COMMAND  ? LITRYN_SCOPE_COMMAND
           : code < LITRYN_PUBLISHING_HINT_PROBLEM_BASE     ? LITRYN_SCOPE_NONE
           : hint == LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN ? LITRYN_SCOPE_COMMAND
           : hint == LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION  ? LITRYN_SCOPE_OPTION
           : hint == LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN   ? LITRYN_SCOPE_STYLE
           : hint == LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN   ? LITRYN_SCOPE_VALUE
           : hint == LITRYN_PUBLISHING_HINT_VALUE_KIND      ? LITRYN_SCOPE_PAINT
           : hint == LITRYN_PUBLISHING_HINT_MATH_NAME       ? LITRYN_SCOPE_MATH
                                                            : LITRYN_SCOPE_NONE;
}

/* A name's bytes: letters, digits and hyphens (LANGUAGE §12 "Tokens"), with a library's
 * qualifier before a dot where `qualified`. */
static size_t name_end(const unsigned char *bytes, size_t length, size_t at, bool qualified)
{
    if (at >= length || !litryn_name_start(bytes[at], false))
    {
        return at;
    }
    while (at < length && (litryn_name_continues(bytes[at], at + 1 < length ? bytes[at + 1] : -1) ||
                           (qualified && bytes[at] == '.' && at + 1 < length &&
                            litryn_name_start(bytes[at + 1], false))))
    {
        ++at;
    }
    return at;
}

static size_t spaces(const unsigned char *bytes, size_t length, size_t at);

/* Whether the name bytes[from, to) is the whole value of a paint option: `color:`, `fill:`,
 * `stroke:`, `paint:` or one ending `-color:`. */
static bool paint_value(const unsigned char *bytes, size_t length, size_t from, size_t to)
{
    const size_t after = spaces(bytes, length, to);
    if (after < length && bytes[after] != ',' && bytes[after] != ')' && bytes[after] != '}')
    {
        return false;
    }
    size_t at = from;
    while (at > 0 && (bytes[at - 1] == ' ' || bytes[at - 1] == '\t'))
    {
        --at;
    }
    if (at == 0 || bytes[at - 1] != ':')
    {
        return false;
    }
    --at;
    while (at > 0 && (bytes[at - 1] == ' ' || bytes[at - 1] == '\t'))
    {
        --at;
    }
    size_t key = at;
    while (key > 0 && ((bytes[key - 1] >= 'a' && bytes[key - 1] <= 'z') || bytes[key - 1] == '-'))
    {
        --key;
    }
    const size_t n = at - key;
    const char *k = (const char *)bytes + key;
    return (n == 5 && !memcmp(k, "color", 5)) || (n == 4 && !memcmp(k, "fill", 4)) ||
           (n == 6 && !memcmp(k, "stroke", 6)) || (n == 5 && !memcmp(k, "paint", 5)) ||
           (n > 6 && !memcmp(k + n - 6, "-color", 6));
}

bool litryn_scope_written(litryn_scope_kind kind, const unsigned char *bytes, size_t length,
                          size_t start, size_t *from, size_t *to)
{
    const bool called = kind == LITRYN_SCOPE_COMMAND || kind == LITRYN_SCOPE_MATH;
    if (kind == LITRYN_SCOPE_NONE || start >= length || (called && bytes[start] != '\\'))
    {
        return false;
    }
    *from = start + (called ? 1 : 0);
    *to = name_end(bytes, length, *from, kind == LITRYN_SCOPE_COMMAND);
    return *to > *from && (kind != LITRYN_SCOPE_PAINT || paint_value(bytes, length, *from, *to));
}

static size_t spaces(const unsigned char *bytes, size_t length, size_t at)
{
    while (at < length &&
           (bytes[at] == ' ' || bytes[at] == '\t' || bytes[at] == '\n' || bytes[at] == '\r'))
    {
        ++at;
    }
    return at;
}

/* Where `\word(` is written at bytes[at], the byte after its parenthesis; 0 otherwise. */
static size_t opens(const unsigned char *bytes, size_t length, size_t at, const char *word)
{
    const size_t n = strlen(word);
    if (at + n + 2 > length || bytes[at] != '\\' || memcmp(bytes + at + 1, word, n) ||
        bytes[at + 1 + n] != '(')
    {
        return 0;
    }
    return at + n + 2;
}

/* Each `\style(name, …)` or `\style(name: name, …)`. */
static void offer_styles(litryn_close_name *search, const unsigned char *bytes, size_t length)
{
    for (size_t at = 0; at < length; ++at)
    {
        size_t p = opens(bytes, length, at, "style");
        if (!p)
        {
            continue;
        }
        p = spaces(bytes, length, p);
        size_t end = name_end(bytes, length, p, false);
        size_t after = spaces(bytes, length, end);
        if (end - p == 4 && !memcmp(bytes + p, "name", 4) && after < length && bytes[after] == ':')
        {
            p = spaces(bytes, length, after + 1);
            end = name_end(bytes, length, p, false);
            after = spaces(bytes, length, end);
        }
        if (end > p && after < length && (bytes[after] == ',' || bytes[after] == ')'))
        {
            litryn_close_name_offer(search, (const char *)bytes + p, end - p);
        }
    }
}

/* Each `name:` a `\let(…)` writes at its own level. */
static void offer_values(litryn_close_name *search, const unsigned char *bytes, size_t length)
{
    for (size_t at = 0; at < length; ++at)
    {
        size_t p = opens(bytes, length, at, "let");
        for (size_t depth = 1; p && p < length && depth;)
        {
            const size_t end = depth == 1 ? name_end(bytes, length, p, false) : p;
            if (end > p)
            {
                if (spaces(bytes, length, end) < length && bytes[spaces(bytes, length, end)] == ':')
                {
                    litryn_close_name_offer(search, (const char *)bytes + p, end - p);
                }
                p = end;
                continue;
            }
            const unsigned char c = bytes[p++];
            depth += c == '(' || c == '[' || c == '{';
            depth -= c == ')' || c == ']' || c == '}';
            if (c == '"')
            {
                while (p < length && bytes[p] != '"')
                {
                    p += bytes[p] == '\\' ? 2 : 1;
                }
                ++p;
            }
        }
    }
}

bool litryn_scope_option_owner(const unsigned char *bytes, size_t length, size_t start,
                               size_t *from, size_t *to)
{
    size_t depth = 0;
    for (size_t at = start < length ? start : length; at > 0; --at)
    {
        const unsigned char c = bytes[at - 1];
        if (c == ')' || c == ']' || c == '}')
        {
            ++depth;
        }
        else if ((c == '(' || c == '[' || c == '{') && depth)
        {
            --depth;
        }
        else if (c == '(')
        {
            size_t begin = at - 1;
            while (begin > 0 && (litryn_name_start(bytes[begin - 1], false) ||
                                 (bytes[begin - 1] >= '0' && bytes[begin - 1] <= '9') ||
                                 bytes[begin - 1] == '-' || bytes[begin - 1] == '.'))
            {
                --begin;
            }
            if (begin == 0 || bytes[begin - 1] != '\\' || begin == at - 1)
            {
                return false;
            }
            *from = begin;
            *to = at - 1;
            return true;
        }
        else if (c == '[' || c == '{')
        {
            return false;
        }
    }
    return false;
}

size_t litryn_scope_option_takers(const unsigned char *name, size_t length,
                                  const unsigned char *owner, size_t owner_length, const char **out,
                                  size_t capacity)
{
    size_t count = 0;
    for (size_t i = 0; i < sizeof(litryn_command_options) / sizeof(litryn_command_options[0]); ++i)
    {
        const char *command = litryn_command_options[i][0];
        const char *option = litryn_command_options[i][1];
        if (strlen(option) == length && !memcmp(option, name, length) &&
            !(strlen(command) == owner_length && !memcmp(command, owner, owner_length)))
        {
            if (count < capacity)
            {
                out[count] = command;
            }
            ++count;
        }
    }
    return count;
}

void litryn_scope_offer(litryn_close_name *search, litryn_scope_kind kind,
                        const unsigned char *bytes, size_t length, size_t start)
{
    if (kind == LITRYN_SCOPE_COMMAND)
    {
#define OFFER(name, subject) litryn_close_name_offer(search, name, sizeof(name) - 1);
        LITRYN_BUILT_IN_COMMANDS(OFFER)
#undef OFFER
    }
    else if (kind == LITRYN_SCOPE_OPTION)
    {
        size_t from = 0;
        size_t to = 0;
        if (!litryn_scope_option_owner(bytes, length, start, &from, &to))
        {
            return;
        }
        for (size_t i = 0; i < sizeof(litryn_command_options) / sizeof(litryn_command_options[0]);
             ++i)
        {
            const char *command = litryn_command_options[i][0];
            if (strlen(command) == to - from && !memcmp(command, bytes + from, to - from))
            {
                litryn_close_name_offer(search, litryn_command_options[i][1],
                                        strlen(litryn_command_options[i][1]));
            }
        }
    }
    else if (kind == LITRYN_SCOPE_STYLE)
    {
        offer_styles(search, bytes, length);
    }
    else if (kind == LITRYN_SCOPE_VALUE || kind == LITRYN_SCOPE_PAINT)
    {
        offer_values(search, bytes, length);
        const size_t colours = sizeof(litryn_built_in_colours) / sizeof(*litryn_built_in_colours);
        for (size_t i = 0; kind == LITRYN_SCOPE_PAINT && i < colours; ++i)
        {
            litryn_close_name_offer(search, litryn_built_in_colours[i],
                                    strlen(litryn_built_in_colours[i]));
        }
    }
}

/* The name written as `name:` directly before bytes[at], spaces between: bytes[*from, *to). */
static bool option_before(const unsigned char *bytes, size_t at, size_t *from, size_t *to)
{
    while (at > 0 && (bytes[at - 1] == ' ' || bytes[at - 1] == '\t' || bytes[at - 1] == '\n' ||
                      bytes[at - 1] == '\r'))
    {
        --at;
    }
    if (at == 0 || bytes[at - 1] != ':')
    {
        return false;
    }
    --at;
    while (at > 0 && (bytes[at - 1] == ' ' || bytes[at - 1] == '\t'))
    {
        --at;
    }
    *to = at;
    while (at > 0 && (litryn_name_start(bytes[at - 1], false) ||
                      (bytes[at - 1] >= '0' && bytes[at - 1] <= '9') || bytes[at - 1] == '-'))
    {
        --at;
    }
    *from = at;
    return *to > *from && litryn_name_start(bytes[*from], false);
}

/* The parenthesis that opens the innermost group holding bytes[at]: its offset, or `length` when
 * a bracket or brace holds it first, or nothing does. */
static size_t group_open(const unsigned char *bytes, size_t length, size_t at)
{
    size_t depth = 0;
    for (; at > 0; --at)
    {
        const unsigned char c = bytes[at - 1];
        if (c == ')' || c == ']' || c == '}')
        {
            ++depth;
        }
        else if ((c == '(' || c == '[' || c == '{') && depth)
        {
            --depth;
        }
        else if (c == '(')
        {
            return at - 1;
        }
        else if (c == '[' || c == '{')
        {
            return length;
        }
    }
    return length;
}

/* The value matrix row of the option `property` (NUL-terminated) in the first context the
 * built-in command bytes[owner, owner_end) reads its options in that has one. */
static const litryn_value_row *option_row(const unsigned char *bytes, size_t owner,
                                          size_t owner_end, const char *property)
{
    for (size_t i = 0; i < sizeof(litryn_command_contexts) / sizeof(*litryn_command_contexts); ++i)
    {
        const char *command = litryn_command_contexts[i][0];
        if (strlen(command) == owner_end - owner &&
            !memcmp(command, bytes + owner, owner_end - owner))
        {
            const litryn_value_row *row =
                litryn_value_matrix_find(litryn_command_contexts[i][1], property);
            if (row)
            {
                return row;
            }
        }
    }
    return NULL;
}

bool litryn_scope_option_takes(const unsigned char *bytes, size_t length, size_t start, char *note,
                               size_t capacity)
{
    /* The option's name, then each record's holding it, outwards, to the call. */
    size_t from[4];
    size_t to[4];
    size_t names = 0;
    size_t at = start < length ? start : length;
    size_t owner = 0;
    size_t owner_end = 0;
    for (;;)
    {
        if (names == 4 || !option_before(bytes, at, &from[names], &to[names]))
        {
            return false;
        }
        at = group_open(bytes, length, from[names++]);
        if (at == length)
        {
            return false;
        }
        if (litryn_scope_option_owner(bytes, length, at + 1, &owner, &owner_end) && owner_end == at)
        {
            break; /* `\name(`: the call. */
        }
    }
    /* `word-spacing.min` as the value matrix names it, else the outermost option alone. */
    char property[128] = "";
    size_t used = 0;
    for (size_t i = names; i-- > 0;)
    {
        const size_t n = to[i] - from[i];
        if (used + n + 2 > sizeof(property))
        {
            return false;
        }
        if (used)
        {
            property[used++] = '.';
        }
        memcpy(property + used, bytes + from[i], n);
        used += n;
        property[used] = 0;
    }
    const litryn_value_row *row = option_row(bytes, owner, owner_end, property);
    size_t said = names;
    if (!row && names > 1)
    {
        property[to[names - 1] - from[names - 1]] = 0;
        row = option_row(bytes, owner, owner_end, property);
        said = 1;
    }
    if (!row)
    {
        return false;
    }
    if (said == 1)
    {
        (void)snprintf(note, capacity, "`%s` takes %s", property, row->expected);
    }
    else
    {
        /* `min` in `word-spacing` takes … */
        const char *last = strrchr(property, '.');
        (void)snprintf(note, capacity, "`%s` in `%.*s` takes %s", last + 1, (int)(last - property),
                       property, row->expected);
    }
    return true;
}
