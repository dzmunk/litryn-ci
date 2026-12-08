#include "lua_language.h"

#include <string.h>

static bool digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static bool letter(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool hex(unsigned char c)
{
    return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* Return the end of a long string/comment, or its start if there is no opener.
 * An unterminated opener consumes the remainder; the VM diagnoses its syntax. */
static size_t long_end(const unsigned char *s, size_t n, size_t start, bool *admitted)
{
    if (start == n || s[start] != '[')
    {
        return start;
    }
    size_t i = start + 1;
    while (i < n && s[i] == '=')
    {
        ++i;
    }
    if (i == n || s[i] != '[')
    {
        return start;
    }
    const size_t equals = i - start - 1;
    for (++i; i < n; ++i)
    {
        if (equals == 0 && s[i] == '[' && i + 1 < n && s[i + 1] == '[')
        {
            *admitted = false;
        }
        if (s[i] != ']')
        {
            continue;
        }
        size_t j = i + 1;
        while (j < n && s[j] == '=')
        {
            ++j;
        }
        if (j < n && s[j] == ']' && j - i - 1 == equals)
        {
            return j + 1;
        }
    }
    return n;
}

bool litryn_lua_language_admits(const unsigned char *s, size_t n)
{
    /* lua_load does not accept a script-file shebang in PUC Lua 5.1. */
    if (n && s[0] == '#')
    {
        return false;
    }
    bool admitted = true;
    for (size_t i = 0; i < n;)
    {
        unsigned char c = s[i];
        if (c == '-' && i + 1 < n && s[i + 1] == '-')
        {
            i += 2;
            const size_t end = long_end(s, n, i, &admitted);
            if (!admitted)
            {
                return false;
            }
            if (end != i)
            {
                i = end;
            }
            else
            {
                while (i < n && s[i] != '\r' && s[i] != '\n')
                {
                    ++i;
                }
            }
            continue;
        }
        if (c == '[')
        {
            const size_t end = long_end(s, n, i, &admitted);
            if (!admitted)
            {
                return false;
            }
            if (end != i)
            {
                i = end;
                continue;
            }
        }
        if (c == '\'' || c == '"')
        {
            const unsigned char quote = c;
            ++i;
            while (i < n && s[i] != quote)
            {
                if (s[i++] != '\\')
                {
                    continue;
                }
                if (i == n)
                {
                    break;
                }
                c = s[i++];
                if (digit(c))
                {
                    unsigned value = (unsigned)(c - '0');
                    for (unsigned k = 1; k < 3 && i < n && digit(s[i]); ++k)
                    {
                        value = value * 10 + (unsigned)(s[i++] - '0');
                    }
                    if (value > 255)
                    {
                        return false;
                    }
                }
                else if (!c || !strchr("abfnrtv\\\"'\r\n", c))
                {
                    return false;
                }
            }
            if (i < n)
            {
                ++i;
            }
            continue;
        }
        if (letter(c))
        {
            const size_t start = i++;
            while (i < n && (letter(s[i]) || digit(s[i])))
            {
                ++i;
            }
            const size_t length = i - start;
            /* These are names in PUC 5.1 but keywords in the pinned LuaJIT.
             * Refuse them consistently, including identifier positions. */
            if ((length == 4 && memcmp(s + start, "goto", 4) == 0) ||
                (length == 5 && memcmp(s + start, "const", 5) == 0) ||
                (length == 8 && memcmp(s + start, "continue", 8) == 0))
            {
                return false;
            }
            continue;
        }
        if (digit(c) || (c == '.' && i + 1 < n && digit(s[i + 1])))
        {
            if (c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X'))
            {
                i += 2;
                const size_t start = i;
                while (i < n && hex(s[i]))
                {
                    ++i;
                }
                if (i == start || (i < n && (letter(s[i]) || s[i] == '.')))
                {
                    return false;
                }
            }
            else
            {
                while (i < n && digit(s[i]))
                {
                    ++i;
                }
                if (i < n && s[i] == '.')
                {
                    ++i;
                    while (i < n && digit(s[i]))
                    {
                        ++i;
                    }
                }
                if (i < n && (s[i] == 'e' || s[i] == 'E'))
                {
                    ++i;
                    if (i < n && (s[i] == '+' || s[i] == '-'))
                    {
                        ++i;
                    }
                    const size_t start = i;
                    while (i < n && digit(s[i]))
                    {
                        ++i;
                    }
                    if (i == start)
                    {
                        return false;
                    }
                }
                if (i < n && letter(s[i]))
                {
                    return false;
                }
            }
            continue;
        }
        /* LuaJIT-only operators, binary chunks, BOM/shebang and non-ASCII names
         * cannot enter the standard text loader. Strings/comments remain opaque. */
        if (!c || c >= 127 || c == 27 || strchr("?!&|\\", c))
        {
            return false;
        }
        if (i + 1 < n && strchr("+-*/%^", c) && s[i + 1] == '=')
        {
            return false;
        }
        if (c == '.' && i + 2 < n && s[i + 1] == '.' && s[i + 2] == '=')
        {
            return false;
        }
        if (c == '~' && (i + 1 == n || s[i + 1] != '='))
        {
            return false;
        }
        if (i + 1 < n && ((c == ':' && s[i + 1] == ':') || (c == '<' && s[i + 1] == '<') ||
                          (c == '>' && s[i + 1] == '>') || (c == '-' && s[i + 1] == '>') ||
                          (c == '/' && s[i + 1] == '/')))
        {
            return false;
        }
        ++i;
    }
    return true;
}
