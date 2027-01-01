#include "new_command.h"
#include "close_name.h"
#include "litryn/vector.h"
#include "platform.h"
#include "program_files.h"
#include "starter_catalogue.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum
{
    NEW_DONE = 0,
    NEW_OPERATIONAL = 1,
    NEW_USAGE = 2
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

/* The whole of `path` into `out`, replacing what it held: false when it cannot be read or held. */
static bool read_whole(const char *path, litryn_vector *out)
{
    out->length = 0;
    FILE *file = litryn_platform_open(path, "rb");
    if (!file)
    {
        return false;
    }
    bool read = true;
    unsigned char chunk[4096]; /* Read a piece at a time, held whole. */
    for (size_t n; read && (n = fread(chunk, 1, sizeof(chunk), file)) != 0;)
    {
        read = litryn_vector_append(out, chunk, n) == LITRYN_OK;
    }
    read = read && !ferror(file);
    fclose(file);
    return read;
}

/* `parts` joined into `out`, NUL-ended, replacing what it held: false when it cannot be held. */
static bool joined(litryn_vector *out, const char *const *parts, const size_t *lengths, size_t n)
{
    out->length = 0;
    bool held = true;
    for (size_t i = 0; held && i < n; ++i)
    {
        held = litryn_vector_append(out, parts[i], lengths[i]) == LITRYN_OK;
    }
    return held && litryn_vector_append(out, "", 1) == LITRYN_OK;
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

/* A span of a starter's bytes. */
typedef struct span
{
    size_t from, length;
} span;

/* The image files `bytes` names, \image("path", ...), each a span of them: relative paths inside
 * the starters' directory, however many. False when they cannot be held. */
static bool assets(const unsigned char *bytes, size_t length, litryn_vector *out)
{
    static const char opener[] = "\\image(\"";
    for (size_t at = 0; at + sizeof(opener) - 1 < length; ++at)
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
        if (end == length || bytes[end] != '"' || end == from || bytes[from] == '/' ||
            memchr(bytes + from, '\\', end - from) || memchr(bytes + from, 0, end - from))
        {
            continue;
        }
        bool upward = false;
        for (size_t i = from; i + 1 < end && !upward; ++i)
        {
            upward = bytes[i] == '.' && bytes[i + 1] == '.';
        }
        const span named = {from, end - from};
        if (!upward && litryn_vector_append(out, &named, 1) != LITRYN_OK)
        {
            return false;
        }
    }
    return true;
}

static bool exists(const char *path)
{
    litryn_platform_status status;
    return litryn_platform_status_of(path, &status);
}

/* Whether `c` separates a path's directories. */
static bool separator(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

/* Writes `bytes` as the new file `path`, never replacing one, making the directories it names:
 * each read in place, the path cut at its separator and restored. */
static bool create(char *path, const unsigned char *bytes, size_t length)
{
    for (char *at = path; *at; ++at)
    {
        if (!separator(*at))
        {
            continue;
        }
        const char cut = *at;
        *at = 0;
        const bool made = at == path || (at == path + 2 && path[1] == ':') || exists(path) ||
                          litryn_platform_make_directory(path);
        *at = cut;
        if (!made)
        {
            return false;
        }
    }
    FILE *file = litryn_platform_open(path, "wbx");
    if (!file)
    {
        return false;
    }
    const bool written = !length || fwrite(bytes, 1, length, file) == length;
    return fclose(file) == 0 && written;
}

/* The paths of a starter's image, as it is read and as it is written beside FILE. */
static bool image_paths(const char *starters, const char *file, const litryn_vector *bytes,
                        span named, litryn_vector *from, litryn_vector *to)
{
    const char *const image = (const char *)bytes->data + named.from;
    const char *slash = litryn_platform_last_separator(file);
    const size_t directory = slash ? (size_t)(slash - file) + 1 : 0;
    const char *const read[] = {starters, "/", image};
    const size_t read_lengths[] = {strlen(starters), 1, named.length};
    const char *const written[] = {file, image};
    const size_t written_lengths[] = {directory, named.length};
    return joined(from, read, read_lengths, 3) && joined(to, written, written_lengths, 2);
}

/* FILE made a copy of the starter in the folder `starters`, with its images beside it: the exit
 * status. */
static int make(const char *starters, const char *file, const char *starter, litryn_vector *bytes,
                litryn_vector *asset, litryn_vector *copied, litryn_vector *path,
                litryn_vector *names, litryn_vector *from, litryn_vector *to)
{
    const char *const parts[] = {starters, "/", starter, ".litryn"};
    const size_t lengths[] = {strlen(starters), 1, strlen(starter), 7};
    if (!joined(path, parts, lengths, 4) || !read_whole(path->data, bytes))
    {
        fprintf(stderr, "litryn new: cannot read the starter %s\n",
                path->length ? (const char *)path->data : starter);
        return NEW_OPERATIONAL;
    }
    if (exists(file))
    {
        return usage("FILE exists, and is never replaced:", file);
    }
    /* Each image the starter shows goes beside FILE at the path it names, which must be free. An
     * image already there with the starter's bytes is kept; another refuses. */
    if (!assets(bytes->data, bytes->length, names))
    {
        fputs("litryn new: out of memory\n", stderr);
        return NEW_OPERATIONAL;
    }
    const span *named = names->data;
    for (size_t i = 0; i < names->length; ++i)
    {
        if (!image_paths(starters, file, bytes, named[i], from, to) ||
            !read_whole(from->data, asset))
        {
            fprintf(stderr, "litryn new: cannot read the starter's image %s\n",
                    from->length ? (const char *)from->data : starter);
            return NEW_OPERATIONAL;
        }
        if (exists(to->data) &&
            (!read_whole(to->data, copied) || copied->length != asset->length ||
             (asset->length && memcmp(copied->data, asset->data, asset->length))))
        {
            return usage("the starter's image would replace a file:", to->data);
        }
    }
    for (size_t i = 0; i < names->length; ++i)
    {
        if (!image_paths(starters, file, bytes, named[i], from, to))
        {
            fputs("litryn new: out of memory\n", stderr);
            return NEW_OPERATIONAL;
        }
        if (!exists(to->data) &&
            (!read_whole(from->data, asset) || !create(to->data, asset->data, asset->length)))
        {
            fprintf(stderr, "litryn new: cannot copy %s to %s\n", (const char *)from->data,
                    (const char *)to->data);
            return NEW_OPERATIONAL;
        }
    }
    const char *const whole[] = {file};
    const size_t whole_length[] = {strlen(file)};
    if (!joined(path, whole, whole_length, 1) || !create(path->data, bytes->data, bytes->length))
    {
        fprintf(stderr, "litryn new: cannot write %s\n", file);
        return NEW_OPERATIONAL;
    }
    return NEW_DONE;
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
    if (litryn_close_name_start(&search, litryn_allocator_system(), (const unsigned char *)starter,
                                strlen(starter)) != LITRYN_OK)
    {
        fputs("litryn new: out of memory\n", stderr);
        return NEW_OPERATIONAL;
    }
    bool known = false;
    for (size_t i = 0; !known && i < sizeof(litryn_starters) / sizeof(*litryn_starters); ++i)
    {
        known = !strcmp(litryn_starters[i].id, starter);
        litryn_close_name_offer(&search, litryn_starters[i].id, strlen(litryn_starters[i].id));
    }
    if (!known)
    {
        size_t count = 0;
        const litryn_close_found *close = litryn_close_name_found(&search, &count);
        fprintf(stderr, "litryn new: no starter is named %s", starter);
        if (count)
        {
            fprintf(stderr, "; did you mean `%.*s`?", (int)close->length, close->name);
        }
        fputs("\n", stderr);
        list(stderr);
        litryn_close_name_finish(&search);
        return NEW_USAGE;
    }
    litryn_close_name_finish(&search);
    const litryn_allocator a = litryn_allocator_system();
    litryn_vector bytes;
    litryn_vector asset;
    litryn_vector copied;
    litryn_vector path;
    litryn_vector names;
    litryn_vector from;
    litryn_vector to;
    litryn_vector *const held[] = {&bytes, &asset, &copied, &path, &names, &from, &to};
    for (size_t i = 0; i < sizeof(held) / sizeof(*held); ++i)
    {
        litryn_vector_init(held[i], a, held[i] == &names ? sizeof(span) : 1,
                           held[i] == &names ? _Alignof(span) : 1);
    }
    litryn_program_files program;
    int status = NEW_OPERATIONAL;
    if (litryn_program_files_find(a, &program) == LITRYN_OK)
    {
        status = make(program.starters, file, starter, &bytes, &asset, &copied, &path, &names,
                      &from, &to);
    }
    else
    {
        fputs("litryn new: out of memory\n", stderr);
    }
    litryn_program_files_release(&program);
    for (size_t i = 0; i < sizeof(held) / sizeof(*held); ++i)
    {
        litryn_vector_destroy(held[i]);
    }
    return status;
}
