#include "project_reader.h"
#include "resource_digest.h"
#include <stdio.h>
#include <string.h>

typedef struct cursor
{
    const unsigned char *at, *end;
} cursor;

typedef struct reader
{
    litryn_project *project;
    litryn_project_report *report;
} reader;

/* One manifest descriptor: path, sha256 and size, optionally a library's source path, and a
 * release face's family and version. */
typedef struct descriptor
{
    /* Held by the project, whole; "" for none. */
    const char *path, *source, *family, *version;
    bool unheld; /* A string could not be held: out of memory, not malformed. */
    unsigned char digest[32];
    size_t size;
} descriptor;

static litryn_result refuse(reader *r, litryn_project_outcome outcome, const char *message,
                            const char *subject)
{
    r->report->outcome = outcome;
    r->report->message = message;
    /* Named whole when it can be held; the refusal stands either way. */
    if (subject &&
        litryn_held_text_copy(&r->report->text, subject, &r->report->subject) != LITRYN_OK)
    {
        r->report->subject = "";
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool literal(cursor *c, const char *text)
{
    const size_t n = strlen(text);
    if ((size_t)(c->end - c->at) < n || memcmp(c->at, text, n))
    {
        return false;
    }
    c->at += n;
    return true;
}

/* A JSON string in a closed alphabet: every admitted value here is free of escapes. */
static bool span(cursor *c, const unsigned char **data, size_t *length)
{
    if (!literal(c, "\""))
    {
        return false;
    }
    const unsigned char *start = c->at;
    while (c->at < c->end && *c->at != '"')
    {
        if (*c->at == '\\' || *c->at < 0x20 || *c->at >= 0x7f)
        {
            return false;
        }
        ++c->at;
    }
    if (c->at == c->end)
    {
        return false;
    }
    *data = start;
    *length = (size_t)(c->at - start);
    ++c->at;
    return true;
}

static bool text_into(cursor *c, char *out, size_t capacity)
{
    const unsigned char *data;
    size_t length;
    if (!span(c, &data, &length) || length >= capacity)
    {
        return false;
    }
    memcpy(out, data, length);
    out[length] = 0;
    return true;
}

/* A JSON string of the closed alphabet held whole in `paths`: false when it is not one, or, with
 * *unheld set, when it cannot be held. */
static bool text_held(cursor *c, litryn_held_text *paths, const char **out, bool *unheld)
{
    const unsigned char *data;
    size_t length;
    if (!span(c, &data, &length))
    {
        return false;
    }
    *unheld = litryn_held_text_hold(paths, data, length, out) != LITRYN_OK;
    return !*unheld;
}

static bool whole_number(cursor *c, size_t *out)
{
    size_t value = 0;
    size_t digits = 0;
    while (c->at < c->end && *c->at >= '0' && *c->at <= '9')
    {
        if (value > (LITRYN_PROJECT_BYTES - 9) / 10 || (digits && value == 0))
        {
            return false; /* Beyond any entry, or a leading zero. */
        }
        value = value * 10 + (size_t)(*c->at++ - '0');
        ++digits;
    }
    *out = value;
    return digits != 0;
}

static int hex_digit(unsigned char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool lowercase_digest(const char *text, unsigned char out[32])
{
    if (strlen(text) != 64)
    {
        return false;
    }
    for (size_t i = 0; i < 32; ++i)
    {
        const int a = hex_digit((unsigned char)text[2 * i]);
        const int b = hex_digit((unsigned char)text[2 * i + 1]);
        if (a < 0 || b < 0)
        {
            return false;
        }
        out[i] = (unsigned char)(a * 16 + b);
    }
    return true;
}

static int base64_value(unsigned char c)
{
    return c >= 'A' && c <= 'Z'   ? c - 'A'
           : c >= 'a' && c <= 'z' ? c - 'a' + 26
           : c >= '0' && c <= '9' ? c - '0' + 52
           : c == '+'             ? 62
           : c == '/'             ? 63
                                  : -1;
}

/* Canonical only: full quads, padding where it must be, zero trailing bits. */
static bool base64_decode(const unsigned char *text, size_t length, unsigned char *out,
                          size_t *out_length)
{
    if (length % 4)
    {
        return false;
    }
    size_t produced = 0;
    for (size_t i = 0; i < length; i += 4)
    {
        const bool last = i + 4 == length;
        const size_t padding = !last ? 0 : text[i + 3] != '=' ? 0 : text[i + 2] != '=' ? 1 : 2;
        int v[4] = {0};
        for (size_t k = 0; k < 4 - padding; ++k)
        {
            v[k] = base64_value(text[i + k]);
            if (v[k] < 0)
            {
                return false;
            }
        }
        if ((padding == 1 && (v[2] & 3)) || (padding == 2 && (v[1] & 15)))
        {
            return false;
        }
        out[produced++] = (unsigned char)((v[0] << 2) | (v[1] >> 4));
        if (padding < 2)
        {
            out[produced++] = (unsigned char)(((v[1] & 15) << 4) | (v[2] >> 2));
        }
        if (padding < 1)
        {
            out[produced++] = (unsigned char)(((v[2] & 3) << 6) | v[3]);
        }
    }
    *out_length = produced;
    return true;
}

static bool digest_path(const char *path, const char *prefix, const char *suffix)
{
    const size_t a = strlen(prefix);
    const size_t b = strlen(suffix);
    unsigned char ignored[32];
    if (strlen(path) != a + 64 + b || strncmp(path, prefix, a) || strcmp(path + a + 64, suffix))
    {
        return false;
    }
    char hex[65];
    memcpy(hex, path + a, 64);
    hex[64] = 0;
    return lowercase_digest(hex, ignored);
}

static bool path_allowed(const char *path)
{
    return !strcmp(path, "source.litryn") || !strcmp(path, "profile.json") ||
           !strcmp(path, "project.json") || digest_path(path, "fonts/", ".ttf") ||
           digest_path(path, "licenses/", ".txt") || digest_path(path, "libraries/", ".litryn") ||
           digest_path(path, "assets/", ".png") || digest_path(path, "assets/", ".jpg") ||
           digest_path(path, "assets/", ".jpeg") || digest_path(path, "assets/", ".tif") ||
           digest_path(path, "assets/", ".tiff") || digest_path(path, "assets/", ".pdf") ||
           digest_path(path, "assets/", ".svg") || digest_path(path, "assets/", ".ttf") ||
           digest_path(path, "assets/", ".otf") || digest_path(path, "assets/", ".ttc") ||
           digest_path(path, "assets/", ".otc") || digest_path(path, "assets/", ".icc") ||
           digest_path(path, "assets/", ".icm") || digest_path(path, "catalogue/", ".ttf") ||
           digest_path(path, "catalogue/", ".otf");
}

static litryn_project_entry *find_entry(const litryn_project *p, const char *path)
{
    for (size_t i = 0; i < p->entry_count; ++i)
    {
        if (!strcmp(p->entries[i].path, path))
        {
            return &p->entries[i];
        }
    }
    return NULL;
}

static litryn_result read_transfer(reader *r, const unsigned char *bytes, size_t length)
{
    static const char malformed[] = "the file is not a canonical project transfer";
    litryn_project *p = r->project;
    cursor c = {bytes, bytes + length};
    if (!literal(&c, "{\n  \"format\": \"litryn-project-transfer\",\n  \"version\": 1,\n"
                     "  \"entries\": [\n"))
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    void *memory = NULL;
    litryn_result s = litryn_allocate(p->allocator, 16 * sizeof(*p->entries),
                                      _Alignof(litryn_project_entry), &memory);
    if (s != LITRYN_OK)
    {
        return s;
    }
    p->entries = memory;
    p->entry_capacity = 16;
    memset(p->entries, 0, 16 * sizeof(*p->entries));
    for (bool first = true;; first = false)
    {
        if (!first && !literal(&c, ",\n"))
        {
            if (literal(&c, "\n  ]\n}\n") && c.at == c.end)
            {
                return LITRYN_OK;
            }
            return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
        }
        /* Grown as entries are read, before anything points into them (DEVELOPMENT "No artificial
         * limits"). */
        if (p->entry_count == p->entry_capacity)
        {
            if (p->entry_capacity > SIZE_MAX / 2 / sizeof(*p->entries))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            const size_t grown = p->entry_capacity * 2;
            void *next = NULL;
            s = litryn_allocate(p->allocator, grown * sizeof(*p->entries),
                                _Alignof(litryn_project_entry), &next);
            if (s != LITRYN_OK)
            {
                return s;
            }
            memcpy(next, p->entries, p->entry_count * sizeof(*p->entries));
            memset((litryn_project_entry *)next + p->entry_count, 0,
                   (grown - p->entry_count) * sizeof(*p->entries));
            litryn_deallocate(p->allocator, p->entries, p->entry_capacity * sizeof(*p->entries),
                              _Alignof(litryn_project_entry));
            p->entries = next;
            p->entry_capacity = grown;
        }
        litryn_project_entry *e = &p->entries[p->entry_count];
        const unsigned char *encoded;
        size_t encoded_length;
        bool unheld = false;
        if (!literal(&c, "    {\n      \"path\": ") ||
            !text_held(&c, &p->paths, &e->path, &unheld) || !literal(&c, ",\n      \"bytes\": ") ||
            !span(&c, &encoded, &encoded_length) || !literal(&c, "\n    }"))
        {
            return unheld ? LITRYN_ERROR_OUT_OF_MEMORY
                          : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
        }
        if (!path_allowed(e->path))
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "the project has an unknown entry path",
                          e->path);
        }
        if (p->entry_count && strcmp(p->entries[p->entry_count - 1].path, e->path) >= 0)
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "project entries are out of order", e->path);
        }
        const size_t capacity = encoded_length / 4 * 3 + 1;
        memory = NULL;
        s = litryn_allocate(p->allocator, capacity, 1, &memory);
        if (s != LITRYN_OK)
        {
            return s;
        }
        e->bytes = memory;
        e->capacity = capacity;
        ++p->entry_count;
        size_t decoded = 0;
        if (!base64_decode(encoded, encoded_length, e->bytes, &decoded))
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "a project entry is not canonical base64",
                          e->path);
        }
        e->length = decoded;
    }
}

static bool read_descriptor(cursor *c, litryn_held_text *paths, const char *indent, bool library,
                            bool release, descriptor *out)
{
    char line[64];
    char hex[65];
    (void)snprintf(line, sizeof(line), "{\n%s  \"path\": ", indent);
    if (!literal(c, line) || !text_held(c, paths, &out->path, &out->unheld))
    {
        return false;
    }
    (void)snprintf(line, sizeof(line), ",\n%s  \"sha256\": ", indent);
    if (!literal(c, line) || !text_into(c, hex, sizeof(hex)) || !lowercase_digest(hex, out->digest))
    {
        return false;
    }
    (void)snprintf(line, sizeof(line), ",\n%s  \"size\": ", indent);
    if (!literal(c, line) || !whole_number(c, &out->size))
    {
        return false;
    }
    if (library)
    {
        (void)snprintf(line, sizeof(line), ",\n%s  \"source\": ", indent);
        const unsigned char *named = NULL;
        size_t named_length = 0;
        if (!literal(c, line) || !span(c, &named, &named_length))
        {
            return false;
        }
        out->unheld = litryn_held_text_hold(paths, named, named_length, &out->source) != LITRYN_OK;
        if (out->unheld)
        {
            return false;
        }
    }
    if (release)
    {
        (void)snprintf(line, sizeof(line), ",\n%s  \"family\": ", indent);
        if (!literal(c, line) || !text_held(c, paths, &out->family, &out->unheld) ||
            !out->family[0])
        {
            return false;
        }
        (void)snprintf(line, sizeof(line), ",\n%s  \"version\": ", indent);
        if (!literal(c, line) || !text_held(c, paths, &out->version, &out->unheld) ||
            !out->version[0])
        {
            return false;
        }
    }
    (void)snprintf(line, sizeof(line), "\n%s}", indent);
    return literal(c, line);
}

/* The bytes a descriptor lists must be present and match; `seen` proves closure. */
static litryn_result admit(reader *r, const descriptor *d, bool seen[],
                           const litryn_project_entry **out)
{
    litryn_project *p = r->project;
    litryn_project_entry *e = find_entry(p, d->path);
    if (!e)
    {
        return refuse(r, LITRYN_PROJECT_IDENTITY, "a listed project entry is absent", d->path);
    }
    litryn_result s = litryn_resource_digest(e->bytes, e->length, e->digest);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (e->length != d->size || memcmp(e->digest, d->digest, 32))
    {
        return refuse(r, LITRYN_PROJECT_IDENTITY,
                      "a project entry's bytes differ from the identity pinned in project.json",
                      d->path);
    }
    seen[e - p->entries] = true;
    *out = e;
    return LITRYN_OK;
}

/* A release face's path: its family's directory (lowercase letters, digits and hyphens) and a file
 * name, a `.ttf` or `.otf`. */
static bool release_path_valid(const char *path)
{
    const char *slash = strchr(path, '/');
    if (!slash || slash == path)
    {
        return false;
    }
    for (const char *c = path; c < slash; ++c)
    {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
        {
            return false;
        }
    }
    const size_t n = strlen(slash + 1);
    if (n < 5 || (strcmp(slash + n - 3, ".ttf") && strcmp(slash + n - 3, ".otf")))
    {
        return false;
    }
    for (const char *c = slash + 1; *c; ++c)
    {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
              *c == '.' || *c == '_' || *c == '-'))
        {
            return false;
        }
    }
    return true;
}

/* The extension an asset entry keeps: the one its source path has. */
static const char *asset_suffix(const char *source)
{
    const char *dot = strrchr(source, '.');
    return dot ? dot : "";
}

static litryn_result read_group(reader *r, cursor *c, const char *key, const char *prefix,
                                const char *suffix, size_t limit, bool library, bool asset,
                                bool release, bool seen[], const litryn_project_entry **items,
                                size_t *count)
{
    static const char malformed[] = "project.json is not canonical";
    char line[64];
    (void)snprintf(line, sizeof(line), "  \"%s\": [", key);
    if (!literal(c, line))
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    if (literal(c, "]"))
    {
        return LITRYN_OK;
    }
    if (!literal(c, "\n"))
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    const char *previous = "";
    size_t n = 0;
    for (;;)
    {
        descriptor d = {.path = "", .source = "", .family = "", .version = ""};
        if (!literal(c, "    ") || !read_descriptor(c, &r->project->paths, "    ",
                                                    library || asset || release, release, &d))
        {
            return d.unheld ? LITRYN_ERROR_OUT_OF_MEMORY
                            : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
        }
        if (n == limit)
        {
            return refuse(r, LITRYN_PROJECT_LIMIT, "the project lists too many entries", d.path);
        }
        char hex[65] = {0};
        for (size_t i = 0; i < 32; ++i)
        {
            (void)snprintf(hex + 2 * i, 3, "%02x", d.digest[i]);
        }
        /* The entry its digest names: its prefix, the digest, its suffix, in place. */
        const char *const ending = asset || release ? asset_suffix(d.source) : suffix;
        const size_t before = strlen(prefix);
        const bool listed = strlen(d.path) == before + 64 + strlen(ending) &&
                            !strncmp(d.path, prefix, before) && !memcmp(d.path + before, hex, 64) &&
                            !strcmp(d.path + before + 64, ending);
        if (!listed || !d.size || strcmp(previous, d.path) >= 0)
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "unordered or mismatched project entry",
                          d.path);
        }
        previous = d.path;
        const litryn_project_entry *e = NULL;
        const litryn_result s = admit(r, &d, seen, &e);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (release)
        {
            litryn_project *p = r->project;
            if (!release_path_valid(d.source))
            {
                return refuse(r, LITRYN_PROJECT_MALFORMED, "invalid release face path", d.source);
            }
            for (size_t i = 0; i < p->catalogue_count; ++i)
            {
                if (!strcmp(p->catalogue[i].path, d.source))
                {
                    return refuse(r, LITRYN_PROJECT_MALFORMED, "duplicate release face", d.source);
                }
            }
            litryn_project_release *face = &p->catalogue[p->catalogue_count++];
            face->path = d.source;
            face->family = d.family;
            face->version = d.version;
            face->entry = e;
        }
        else if (asset)
        {
            litryn_project *p = r->project;
            const unsigned char *named = (const unsigned char *)d.source;
            if (!litryn_resource_path_valid(named, strlen(d.source)) &&
                !litryn_font_path_valid(named, strlen(d.source)) &&
                !litryn_profile_path_valid(named, strlen(d.source)))
            {
                return refuse(r, LITRYN_PROJECT_MALFORMED, "invalid project file path", d.source);
            }
            for (size_t i = 0; i < p->asset_count; ++i)
            {
                if (!strcmp(p->assets[i].path, d.source))
                {
                    return refuse(r, LITRYN_PROJECT_MALFORMED, "duplicate project file path",
                                  d.source);
                }
            }
            p->assets[p->asset_count].path = d.source;
            p->assets[p->asset_count++].entry = e;
        }
        else if (library)
        {
            litryn_project *p = r->project;
            if (!litryn_library_path_valid((const unsigned char *)d.source, strlen(d.source)))
            {
                return refuse(r, LITRYN_PROJECT_MALFORMED, "invalid library path", d.source);
            }
            for (size_t i = 0; i < p->library_count; ++i)
            {
                if (!strcmp(p->libraries[i].path, d.source))
                {
                    return refuse(r, LITRYN_PROJECT_MALFORMED, "duplicate library path", d.source);
                }
            }
            p->libraries[p->library_count].path = d.source;
            p->libraries[p->library_count++].entry = e;
        }
        else if (items)
        {
            items[*count] = e;
            ++*count;
        }
        ++n;
        if (literal(c, "\n  ]"))
        {
            return LITRYN_OK;
        }
        if (!literal(c, ",\n"))
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
        }
    }
}

/* Profile bytes are compared whole by a host holding an expected profile. This host has none:
 * it reads only which verified font file is which face, and takes its layout defaults from
 * the same build's native policy. */
static litryn_result read_fonts(reader *r, const litryn_project_entry *const *fonts,
                                size_t font_count)
{
    static const char *const faces[LITRYN_PROJECT_FONT_FACES] = {"Regular", "Bold", "Italic",
                                                                 "BoldItalic"};
    litryn_project *p = r->project;
    if (!font_count)
    {
        return refuse(r, LITRYN_PROJECT_IDENTITY, "the project carries no fonts", NULL);
    }
    /* Bounded text search over a 64 KiB closed document. */
    const char *text = (const char *)p->profile->bytes;
    const size_t length = p->profile->length;
    for (size_t f = 0; f < LITRYN_PROJECT_FONT_FACES; ++f)
    {
        /* Each record's role and hash are adjacent members, however the file is indented. */
        char role[32];
        const size_t size = (size_t)snprintf(role, sizeof(role), "\"role\": \"%s\",", faces[f]);
        static const char hash[] = "\"sha256\": \"";
        const size_t hash_size = sizeof(hash) - 1;
        const char *found = NULL;
        for (size_t i = 0; i + size + hash_size + 64 <= length && !found; ++i)
        {
            if (memcmp(text + i, role, size))
            {
                continue;
            }
            size_t at = i + size;
            while (at < length && (text[at] == ' ' || text[at] == '\n'))
            {
                ++at;
            }
            if (at + hash_size + 64 <= length && !memcmp(text + at, hash, hash_size))
            {
                found = text + at + hash_size;
            }
        }
        if (!found)
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "profile.json names no font for a face",
                          faces[f]);
        }
        char hex[65];
        memcpy(hex, found, 64);
        hex[64] = 0;
        unsigned char digest[32];
        if (!lowercase_digest(hex, digest))
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "profile.json names an invalid font hash",
                          faces[f]);
        }
        for (size_t k = 0; k < font_count; ++k)
        {
            if (!memcmp(fonts[k]->digest, digest, 32))
            {
                p->fonts[f] = fonts[k];
            }
        }
        if (!p->fonts[f])
        {
            return refuse(r, LITRYN_PROJECT_IDENTITY,
                          "a font the profile names is not in the project", faces[f]);
        }
    }
    return LITRYN_OK;
}

static litryn_result read_manifest_seen(reader *r, bool *seen);

/* Which entries the manifest names, and where its files go: sized to the entries. */
static litryn_result read_manifest(reader *r)
{
    litryn_project *p = r->project;
    if (!p->entry_count)
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, "the project has no project.json", NULL);
    }
    bool *seen = NULL;
    litryn_result s = litryn_allocate(p->allocator, p->entry_count, 1, (void **)&seen);
    if (s == LITRYN_OK)
    {
        memset(seen, 0, p->entry_count);
        s = litryn_allocate(p->allocator, p->entry_count * sizeof(*p->assets),
                            _Alignof(litryn_project_library), (void **)&p->assets);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(p->allocator, p->entry_count * sizeof(*p->libraries),
                            _Alignof(litryn_project_library), (void **)&p->libraries);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(p->allocator, p->entry_count * sizeof(*p->catalogue),
                            _Alignof(litryn_project_release), (void **)&p->catalogue);
    }
    if (s == LITRYN_OK)
    {
        s = read_manifest_seen(r, seen);
    }
    if (seen)
    {
        litryn_deallocate(p->allocator, seen, p->entry_count, 1);
    }
    return s;
}

static litryn_result read_manifest_seen(reader *r, bool *seen)
{
    static const char malformed[] = "project.json is not canonical";
    litryn_project *p = r->project;
    const litryn_project_entry *manifest = find_entry(p, "project.json");
    if (!manifest)
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, "the project has no project.json", NULL);
    }
    seen[manifest - p->entries] = true;
    cursor c = {manifest->bytes, manifest->bytes + manifest->length};
    if (!literal(&c, "{\n  \"format\": \"litryn-project\",\n"))
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    if (!literal(&c, "  \"version\": 5,\n"))
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED,
                      "this project version is not supported; keep source access and re-save it "
                      "from a matching editor",
                      NULL);
    }
    descriptor d = {.path = "", .source = "", .family = "", .version = ""};
    if (!literal(&c, "  \"source\": ") || !read_descriptor(&c, &p->paths, "  ", false, false, &d) ||
        strcmp(d.path, "source.litryn"))
    {
        return d.unheld ? LITRYN_ERROR_OUT_OF_MEMORY
                        : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    litryn_result s = admit(r, &d, seen, &p->source);
    if (s != LITRYN_OK)
    {
        return s;
    }
    d = (descriptor){.path = "", .source = "", .family = "", .version = ""};
    if (!literal(&c, ",\n  \"profile\": ") ||
        !read_descriptor(&c, &p->paths, "  ", false, false, &d) || strcmp(d.path, "profile.json") ||
        !literal(&c, ",\n"))
    {
        return d.unheld ? LITRYN_ERROR_OUT_OF_MEMORY
                        : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    s = admit(r, &d, seen, &p->profile);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_project_entry *fonts[LITRYN_PROJECT_FONT_FACES] = {NULL};
    size_t font_count = 0;
    s = read_group(r, &c, "fonts", "fonts/", ".ttf", LITRYN_PROJECT_FONT_FACES, false, false, false,
                   seen, fonts, &font_count);
    /* The default family's licence and each carried release face's family's, each once. */
    if (s == LITRYN_OK)
    {
        s = literal(&c, ",\n") ? read_group(r, &c, "licenses", "licenses/", ".txt", p->entry_count,
                                            false, false, false, seen, NULL, NULL)
                               : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    if (s == LITRYN_OK)
    {
        s = literal(&c, ",\n") ? read_group(r, &c, "libraries", "libraries/", ".litryn",
                                            p->entry_count, true, false, false, seen, NULL, NULL)
                               : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    if (s == LITRYN_OK)
    {
        s = literal(&c, ",\n") ? read_group(r, &c, "assets", "assets/", "", p->entry_count, false,
                                            true, false, seen, NULL, NULL)
                               : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    if (s == LITRYN_OK)
    {
        s = literal(&c, ",\n") ? read_group(r, &c, "catalogue", "catalogue/", "", p->entry_count,
                                            false, false, true, seen, NULL, NULL)
                               : refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (!literal(&c, "\n}\n") || c.at != c.end)
    {
        return refuse(r, LITRYN_PROJECT_MALFORMED, malformed, NULL);
    }
    for (size_t i = 0; i < p->entry_count; ++i)
    {
        if (!seen[i])
        {
            return refuse(r, LITRYN_PROJECT_MALFORMED, "the project has an unlisted entry",
                          p->entries[i].path);
        }
    }
    return read_fonts(r, fonts, font_count);
}

void litryn_project_destroy(litryn_project *p)
{
    if (!p)
    {
        return;
    }
    litryn_held_text_destroy(&p->paths);
    if (!p->entries)
    {
        return;
    }
    for (size_t i = 0; i < p->entry_count; ++i)
    {
        litryn_deallocate(p->allocator, p->entries[i].bytes, p->entries[i].capacity, 1);
    }
    litryn_deallocate(p->allocator, p->entries, p->entry_capacity * sizeof(*p->entries),
                      _Alignof(litryn_project_entry));
    p->entries = NULL;
    if (p->assets)
    {
        litryn_deallocate(p->allocator, p->assets, p->entry_count * sizeof(*p->assets),
                          _Alignof(litryn_project_library));
        p->assets = NULL;
    }
    if (p->libraries)
    {
        litryn_deallocate(p->allocator, p->libraries, p->entry_count * sizeof(*p->libraries),
                          _Alignof(litryn_project_library));
        p->libraries = NULL;
    }
    if (p->catalogue)
    {
        litryn_deallocate(p->allocator, p->catalogue, p->entry_count * sizeof(*p->catalogue),
                          _Alignof(litryn_project_release));
        p->catalogue = NULL;
    }
}

void litryn_project_report_release(litryn_project_report *report)
{
    if (report)
    {
        litryn_held_text_destroy(&report->text);
        report->subject = "";
    }
}

litryn_result litryn_project_read(litryn_allocator allocator, const void *bytes, size_t length,
                                  litryn_project *out, litryn_project_report *report)
{
    if (!litryn_allocator_is_valid(allocator) || !bytes || !out || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *report = (litryn_project_report){.outcome = LITRYN_PROJECT_READ, .subject = ""};
    litryn_held_text_init(&report->text, allocator);
    *out = (litryn_project){.allocator = allocator};
    litryn_held_text_init(&out->paths, allocator);
    reader r = {.project = out, .report = report};
    litryn_result s = read_transfer(&r, bytes, length);
    if (s == LITRYN_OK)
    {
        s = read_manifest(&r);
    }
    if (s != LITRYN_OK)
    {
        litryn_project_destroy(out);
    }
    if (s == LITRYN_ERROR_INVALID_ARGUMENT && report->outcome != LITRYN_PROJECT_READ)
    {
        return LITRYN_OK;
    }
    return s;
}
