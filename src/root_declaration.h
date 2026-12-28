#ifndef LITRYN_ROOT_DECLARATION_H
#define LITRYN_ROOT_DECLARATION_H
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* True for a single-segment name that a direct-root command declares rather than
 * calls. Shared by the publishing graph and the root paragraph planners, which
 * treat a declaration as a block boundary. `frame` and `image` belong in an ordered body: they
 * stay claimed so the graph says so instead of treating them as prose. */
static inline bool litryn_root_declaration_name(const char *name)
{
    static const char *const names[] = {"page", "paginate", "story",   "frame", "style",
                                        "let",  "image",    "command", "use",   "artwork",
                                        "font", "spread",   "include"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
    {
        if (!strcmp(name, names[i]))
        {
            return true;
        }
    }
    return false;
}

#endif
