#include "command_names.h"
#include <string.h>

bool litryn_name_start(int c, bool command)
{
    (void)command;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* A name is letters, digits and hyphens; a hyphen continues it only before a letter or digit
 * (LANGUAGE §12, "Tokens"). */
bool litryn_name_continues(int byte, int following)
{
    const bool word = litryn_name_start(byte, false) || (byte >= '0' && byte <= '9');
    return word || (byte == '-' && (litryn_name_start(following, false) ||
                                    (following >= '0' && following <= '9')));
}

bool litryn_name_valid(const unsigned char *bytes, size_t length, bool command)
{
    if (length == 0 || bytes == NULL || !litryn_name_start(bytes[0], command))
    {
        return false;
    }
    for (size_t i = 1; i < length; ++i)
    {
        if (!litryn_name_continues(bytes[i], i + 1 < length ? bytes[i + 1] : -1))
        {
            return false;
        }
    }
    return true;
}

bool litryn_command_reserved(const unsigned char *bytes, size_t length)
{
#define MATCH(name) \
    if (length == sizeof(name) - 1 && bytes != NULL && memcmp(bytes, name, length) == 0) \
        return true;
    LITRYN_PLANNED_COMMANDS(MATCH)
#undef MATCH
    return litryn_command_subject(bytes, length) != NULL;
}

bool litryn_command_holds_parts(const unsigned char *bytes, size_t length)
{
#define MATCH(name) \
    if (length == sizeof(name) - 1 && bytes != NULL && memcmp(bytes, name, length) == 0) \
        return true;
    LITRYN_COMMANDS_OF_PARTS(MATCH)
#undef MATCH
    return false;
}

const char *litryn_command_subject(const unsigned char *bytes, size_t length)
{
#define SUBJECT(name, subject) \
    if (length == sizeof(name) - 1 && bytes != NULL && memcmp(bytes, name, length) == 0) \
        return subject;
    LITRYN_BUILT_IN_COMMANDS(SUBJECT)
#undef SUBJECT
    return NULL;
}
