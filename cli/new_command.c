#include "new_command.h"
#include "close_name.h"
#include "starter_catalogue.h"
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* The starters, the editor's File > New files (cli/starter_catalogue.h), in this build's
 * examples/starters. */
#ifndef LITRYN_STARTERS
#define LITRYN_STARTERS "examples/starters"
#endif

enum
{
    NEW_DONE = 0,
    NEW_OPERATIONAL = 1,
    NEW_USAGE = 2,
    PATH_BYTES = 4096,
    /* A starter is a small file; one past this is not one. */
    STARTER_BYTES = 1 << 20,
    ASSETS = 16
};

static const char help[] =
    "Usage: litryn new FILE [--starter NAME]\n"
    "       litryn new\n"
    "\n"
    "Make FILE a new document: a copy of one of the editor's starters (File > New), the\n"
    "blank one unless --starter names another, with the images it shows beside it. FILE\n"
    "is never replaced. With no FILE, list the starters.\n"
    "\n"
    "Exit status:\n"
    "  0  Success\n"
    "  1  A file could not be read or written\n"
    "  2  Usage: FILE exists, or no starter has the name given\n";

static int usage(const char *message, const char *subject)
{
    fprintf(stderr, "litryn new: %s%s%s\nTry: litryn new --help\n", message, subject ? " " : "",
            subject ? subject : "");
    return NEW_USAGE;
}

/* Reads at most `cap` bytes of `path` into `out`: the count, or -1 when it cannot be read or is
 * longer. */
static long read_small(const char *path, unsigned char *out, size_t cap)
{
    FILE *file = fopen(path, "rb");
    if (!file)
    {
        return -1;
    }
    const size_t n = fread(out, 1, cap, file);
    const bool whole = !ferror(file) && feof(file);
    fclose(file);
    return whole ? (long)n : -1;
}

static bool starter_path(const char *name, size_t length, char *out)
{
    const int n = snprintf(out, PATH_BYTES, "%s/%.*s.litryn", LITRYN_STARTERS, (int)length, name);
    return n > 0 && n < PATH_BYTES;
}

static int list(FILE *out)
{
    fprintf(out, "Starters (litryn new FILE --starter NAME; %s when none is named):\n",
            litryn_starters[0].id);
    for (size_t i = 0; i < sizeof(litryn_starters) / sizeof(*litryn_starters); ++i)
    {
        fprintf(out, "  %-12s%s\n", litryn_starters[i].id, litryn_starters[i].description);
    }
    return NEW_DONE;
}

/* The image files `bytes` names, \image("path", ...): relative paths inside the starters'
 * directory. */
static size_t assets(const unsigned char *bytes, size_t length, char paths[ASSETS][PATH_BYTES])
{
    static const char opener[] = "\\image(\"";
    size_t count = 0;
    for (size_t at = 0; at + sizeof(opener) - 1 < length && count < ASSETS; ++at)
    {
        if (memcmp(bytes + at, opener, sizeof(opener) - 1))
        {
            continue;
        }
        const size_t from = at + sizeof(opener) - 1;
        size_t end = from;
        while (end < length && bytes[end] != '"' && bytes[end] != '\n')
        {
            ++end;
        }
        if (end == length || bytes[end] != '"' || end == from || end - from >= PATH_BYTES ||
            bytes[from] == '/' || memchr(bytes + from, '\\', end - from))
        {
            continue;
        }
        memcpy(paths[count], bytes + from, end - from);
        paths[count][end - from] = 0;
        if (!strstr(paths[count], ".."))
        {
            ++count;
        }
    }
    return count;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* Writes `bytes` as the new file `path`, never replacing one, making the directories it names. */
static bool create(const char *path, const unsigned char *bytes, size_t length)
{
    char directory[PATH_BYTES];
    for (const char *slash = strchr(path, '/'); slash; slash = strchr(slash + 1, '/'))
    {
        memcpy(directory, path, (size_t)(slash - path));
        directory[slash - path] = 0;
        if (slash > path && !exists(directory) && mkdir(directory, 0777) != 0 && errno != EEXIST)
        {
            return false;
        }
    }
    FILE *file = fopen(path, "wbx");
    if (!file)
    {
        return false;
    }
    const bool written = fwrite(bytes, 1, length, file) == length;
    return fclose(file) == 0 && written;
}

int litryn_new_command(int argc, char **argv)
{
    const char *file = NULL;
    const char *starter = litryn_starters[0].id;
    for (int i = 0; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--help"))
        {
            fputs(help, stdout);
            return NEW_DONE;
        }
        if (!strcmp(argv[i], "--starter"))
        {
            if (i + 1 == argc || !argv[i + 1][0])
            {
                list(stderr);
                return usage("--starter takes the name of a starter", NULL);
            }
            starter = argv[++i];
        }
        else if (argv[i][0] == '-' || file)
        {
            return usage(argv[i][0] == '-' ? "unknown option" : "one FILE only:", argv[i]);
        }
        else
        {
            file = argv[i];
        }
    }
    if (!file)
    {
        return list(stdout);
    }
    /* The starter, by its name, or the closest name to suggest. */
    litryn_close_name search;
    litryn_close_name_start(&search, (const unsigned char *)starter, strlen(starter));
    bool known = false;
    for (size_t i = 0; !known && i < sizeof(litryn_starters) / sizeof(*litryn_starters); ++i)
    {
        known = !strcmp(litryn_starters[i].id, starter);
        litryn_close_name_offer(&search, litryn_starters[i].id, strlen(litryn_starters[i].id));
    }
    if (!known)
    {
        size_t length = 0;
        const char *close = litryn_close_name_found(&search, &length);
        fprintf(stderr, "litryn new: no starter is named %s", starter);
        if (close)
        {
            fprintf(stderr, "; did you mean `%.*s`?", (int)length, close);
        }
        fputs("\n", stderr);
        list(stderr);
        return NEW_USAGE;
    }
    static unsigned char bytes[STARTER_BYTES];
    static unsigned char asset[STARTER_BYTES];
    static unsigned char copied[STARTER_BYTES];
    char path[PATH_BYTES];
    const long length =
        starter_path(starter, strlen(starter), path) ? read_small(path, bytes, sizeof(bytes)) : -1;
    if (length < 0)
    {
        fprintf(stderr, "litryn new: cannot read the starter %s\n", path);
        return NEW_OPERATIONAL;
    }
    if (exists(file))
    {
        return usage("FILE exists, and is never replaced:", file);
    }
    /* Each image the starter shows goes beside FILE at the path it names, which must be free. */
    static char named[ASSETS][PATH_BYTES];
    static char from[ASSETS][PATH_BYTES];
    static char to[ASSETS][PATH_BYTES];
    const size_t count = assets(bytes, (size_t)length, named);
    const char *slash = strrchr(file, '/');
    const size_t directory = slash ? (size_t)(slash - file) + 1 : 0;
    for (size_t i = 0; i < count; ++i)
    {
        const int a = snprintf(from[i], PATH_BYTES, "%s/%s", LITRYN_STARTERS, named[i]);
        const int b = snprintf(to[i], PATH_BYTES, "%.*s%s", (int)directory, file, named[i]);
        if (a <= 0 || a >= PATH_BYTES || b <= 0 || b >= PATH_BYTES)
        {
            return usage("FILE's path is too long:", file);
        }
    }
    /* An image already there with the starter's bytes is kept; another refuses. */
    bool kept[ASSETS] = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const long n = read_small(from[i], asset, sizeof(asset));
        if (n < 0)
        {
            fprintf(stderr, "litryn new: cannot read the starter's image %s\n", from[i]);
            return NEW_OPERATIONAL;
        }
        if (exists(to[i]))
        {
            const long there = read_small(to[i], copied, sizeof(copied));
            kept[i] = there == n && !memcmp(copied, asset, (size_t)n);
            if (!kept[i])
            {
                return usage("the starter's image would replace a file:", to[i]);
            }
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        const long n = kept[i] ? 0 : read_small(from[i], asset, sizeof(asset));
        if (!kept[i] && (n < 0 || !create(to[i], asset, (size_t)n)))
        {
            fprintf(stderr, "litryn new: cannot copy %s to %s\n", from[i], to[i]);
            return NEW_OPERATIONAL;
        }
    }
    if (!create(file, bytes, (size_t)length))
    {
        fprintf(stderr, "litryn new: cannot write %s\n", file);
        return NEW_OPERATIONAL;
    }
    return NEW_DONE;
}
