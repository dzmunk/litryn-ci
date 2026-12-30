#include "font_catalogue.h"
#include "litryn/vector.h"
#include "math_layout.h"
#include "platform.h"
#include "resource_digest.h"
#include "typography.h"
#include "utf8.h"
#include <stdio.h>
#include <string.h>

#include "font_catalogue_faces.h"

#define FAMILIES (sizeof(catalogue_families) / sizeof(catalogue_families[0]))
#define FACES (sizeof(catalogue_faces) / sizeof(catalogue_faces[0]))
#define SPANS (sizeof(catalogue_spans) / sizeof(catalogue_spans[0]))

size_t litryn_font_catalogue_family_count(void)
{
    return FAMILIES;
}

const litryn_font_catalogue_family *litryn_font_catalogue_family_at(size_t index)
{
    return index < FAMILIES ? &catalogue_families[index] : NULL;
}

size_t litryn_font_catalogue_face_count(void)
{
    return FACES;
}

const litryn_font_catalogue_face *litryn_font_catalogue_face_at(size_t index)
{
    return index < FACES ? &catalogue_faces[index] : NULL;
}

size_t litryn_font_catalogue_find(const unsigned char *name, size_t length)
{
    for (size_t i = 0; name && i < FAMILIES; ++i)
    {
        if (strlen(catalogue_families[i].name) == length &&
            !memcmp(catalogue_families[i].name, name, length))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* Whether some face of the family holds the scalar. */
static bool holds(size_t family, litryn_u32 scalar)
{
    if (family >= FAMILIES)
    {
        return false;
    }
    const litryn_font_catalogue_family *f = &catalogue_families[family];
    size_t low = f->span_first;
    size_t high = f->span_first + f->span_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (catalogue_spans[middle].last < scalar)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < f->span_first + f->span_count && low < SPANS &&
           catalogue_spans[low].first <= scalar;
}

const char *litryn_font_catalogue_directory(size_t family, const char *catalogue,
                                            const char *bundle)
{
    return family < FAMILIES && catalogue_families[family].kind == LITRYN_FONT_CATALOGUE_FALLBACK
               ? bundle
               : catalogue;
}

/* The graphs that say what a document asks of its fonts: its own, then that of each library it uses
 * (litryn_publishing_view.families). */
typedef struct asking
{
    const litryn_publishing_view *graph;
    size_t next; /* The next of its uses, once its own was given. */
    bool begun;
    litryn_publishing_view library;
} asking;

/* The next of them, NULL after the last. */
static const litryn_publishing_view *next_asking(asking *a)
{
    if (!a->begun)
    {
        a->begun = true;
        return a->graph;
    }
    while (a->next < a->graph->use_count)
    {
        const litryn_library_module *module = a->graph->uses[a->next++].module;
        if (module && litryn_publishing_get(litryn_library_module_view(module).graph,
                                            &a->library) == LITRYN_OK)
        {
            return &a->library;
        }
    }
    return NULL;
}

unsigned litryn_font_catalogue_holds(const litryn_publishing_view *graph)
{
    unsigned holds = 0;
    asking of = {.graph = graph};
    for (const litryn_publishing_view *in; (in = next_asking(&of)) != NULL;)
    {
        holds |= in->holds;
    }
    return holds;
}

/* The length of the first name of a list (LITRYN_FONT_FAMILY_SEPARATOR). */
static size_t first_name(const unsigned char *bytes, size_t length)
{
    const unsigned char *end = memchr(bytes, LITRYN_FONT_FAMILY_SEPARATOR, length);
    return end ? (size_t)(end - bytes) : length;
}

/* Whether there is a family of this name (litryn_font_catalogue_unknown). */
static bool there_is(const litryn_font_opentype *fonts, const litryn_publishing_view *graph,
                     const char *family, const unsigned char *name, size_t length)
{
    if (fonts)
    {
        return litryn_font_opentype_family_holds(fonts, (const char *)name, length, ' ') !=
               LITRYN_FONT_OPENTYPE_NO_FAMILY;
    }
    const size_t f = litryn_font_catalogue_find(name, length);
    bool is = (length == strlen(family) && !memcmp(name, family, length)) ||
              (f != SIZE_MAX && catalogue_families[f].kind != LITRYN_FONT_CATALOGUE_MATHS);
    for (size_t i = 0; !is && i < graph->font_count; ++i)
    {
        is = graph->fonts[i].family_length == length &&
             !memcmp(graph->fonts[i].family, name, length);
    }
    return is;
}

litryn_result litryn_font_catalogue_unknown(const litryn_publishing_view *graph,
                                            const litryn_authored_result *authored,
                                            const litryn_font_opentype *fonts, const char *family,
                                            litryn_vector *problems)
{
    litryn_result r = LITRYN_OK;
    bool is = true;
    for (size_t i = 0; r == LITRYN_OK && i < graph->family_name_count; ++i)
    {
        const litryn_publishing_family_name *const name = graph->family_names + i;
        /* Mostly the one named before. */
        if (!i || name->value != name[-1].value || name->at != name[-1].at)
        {
            is = there_is(fonts, graph, family,
                          (const unsigned char *)graph->families[name->value] + name->at,
                          name->length);
        }
        litryn_authored_origin at;
        r = is ? r : litryn_authored_result_whole(authored, name->node, &at);
        if (!is && r == LITRYN_OK)
        {
            const litryn_document_problem missing = {.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                             LITRYN_PUBLISHING_HINT_MISSING_FONT,
                                                     .finder = LITRYN_PROBLEM_LEFT_OUT,
                                                     .origin = at,
                                                     .at = at.start,
                                                     .length = at.length,
                                                     .label = ""};
            r = litryn_vector_append(problems, &missing, 1);
        }
    }
    return r;
}

/* Marks the catalogue family of this name, if there is one: a family the document declares is the
 * declaration's faces, the catalogue's name or not. */
static void name_one(const litryn_publishing_view *graph, const unsigned char *bytes, size_t length,
                     bool *named, bool *any)
{
    const size_t family = litryn_font_catalogue_find(bytes, length);
    bool declared = false;
    for (size_t i = 0; family != SIZE_MAX && !declared && i < graph->font_count; ++i)
    {
        declared = graph->fonts[i].family_length == length &&
                   !memcmp(graph->fonts[i].family, bytes, length);
    }
    if (family != SIZE_MAX && !declared)
    {
        named[family] = *any = true;
    }
}

/* Marks each family that `count` values, each a list, name. */
static void name_all(const litryn_publishing_view *graph, const char *const *values, size_t count,
                     bool *named, bool *any)
{
    for (size_t k = 0; k < count; ++k)
    {
        const unsigned char *const bytes = (const unsigned char *)values[k];
        const size_t length = strlen(values[k]);
        for (size_t at = 0; at < length;)
        {
            const size_t name = first_name(bytes + at, length - at);
            name_one(graph, bytes + at, name, named, any);
            at += name + 1;
        }
    }
}

void litryn_font_catalogue_named(const litryn_publishing_view *graph, const char *code, bool *named,
                                 bool *any)
{
    memset(named, 0, FAMILIES * sizeof(*named));
    *any = false;
    asking of = {.graph = graph};
    for (const litryn_publishing_view *in; (in = next_asking(&of)) != NULL;)
    {
        name_all(graph, in->families, in->family_count, named, any);
        name_all(graph, in->math_fonts, in->math_font_count, named, any);
    }
    if (code && litryn_font_catalogue_holds(graph) & LITRYN_PUBLISHING_HOLDS_CODE)
    {
        name_one(graph, (const unsigned char *)code, strlen(code), named, any);
    }
}

/* What stands for bytes that are not text (LANGUAGE "Problems and their stand-ins"). */
#define REPLACEMENT UINT32_C(0xfffd)

/* The character whose glyph shows `scalar`: itself, U+FFFD for a control character that is not
 * text, or 0 for a tab and what ends a line, which set none. */
static litryn_u32 shown_by(litryn_u32 scalar)
{
    unsigned char bytes[4];
    const size_t length = litryn_utf8_encode_scalar(scalar, bytes);
    if (!litryn_utf8_text_at(bytes, length))
    {
        return REPLACEMENT;
    }
    return scalar < 0x20u || litryn_utf8_line_end_at(bytes, length) ? 0 : scalar;
}

typedef struct scan
{
    unsigned char *seen; /* One bit for each character whose glyph a source needs. */
    litryn_utf8_decoder decoder;
} scan;

static void see(scan *s, litryn_u32 shown)
{
    s->seen[shown >> 3] |= (unsigned char)((shown != 0) << (shown & 7));
}

static litryn_result scan_bytes(void *user, const unsigned char *b, size_t length)
{
    scan *s = user;
    for (size_t i = 0; i < length;)
    {
        const bool fresh = s->decoder.have == 0;
        if (fresh && b[i] >= ' ' && b[i] <= '~')
        {
            see(s, b[i++]);
            continue;
        }
        if (litryn_utf8_decode_byte(&s->decoder, b[i]))
        {
            see(s, shown_by(litryn_utf8_decoded_scalar(&s->decoder)));
        }
        /* A byte that cannot continue a sequence is read again as the next one's first. */
        const bool taken = s->decoder.valid || fresh || (b[i] & 0xc0u) == 0x80u;
        if (!s->decoder.valid)
        {
            see(s, REPLACEMENT);
            /* The next lead byte supplies the new sequence length. */
            s->decoder.have = 0;
            s->decoder.valid = true;
        }
        i += taken;
    }
    return LITRYN_OK;
}

static litryn_result scan_source(scan *s, const litryn_source *source)
{
    s->decoder = (litryn_utf8_decoder){.valid = true};
    const litryn_result r = source
                                ? litryn_source_visit(source, litryn_source_revision(source), 0,
                                                      litryn_source_length(source), scan_bytes, s)
                                : LITRYN_OK;
    if (s->decoder.have)
    {
        see(s, REPLACEMENT); /* A sequence the source's end cuts. */
    }
    return r;
}

/* A `font-family` list joins the lists, as bytes, length first. */
static litryn_result add_list(litryn_vector *lists, const char *bytes, size_t length)
{
    const litryn_result r = litryn_vector_append(lists, &length, sizeof(length));
    return r == LITRYN_OK ? litryn_vector_append(lists, bytes, length) : r;
}

/* Whether one of the same bytes is there. */
static bool has_list(const litryn_vector *lists, const char *bytes, size_t length)
{
    const unsigned char *at = lists->data;
    for (size_t i = 0; i < lists->length;)
    {
        size_t n;
        memcpy(&n, at + i, sizeof(n));
        if (n == length && !memcmp(at + i + sizeof(n), bytes, n))
        {
            return true;
        }
        i += sizeof(n) + n;
    }
    return false;
}

/* Whether a family of the list has a face holding `scalar`: the provider's of that name, else the
 * catalogue's text family. A list naming no family there is has the default one. */
static bool list_holds(const litryn_font_opentype *base, const unsigned char *bytes, size_t length,
                       litryn_u32 scalar)
{
    bool named = false;
    for (size_t at = 0; at < length;)
    {
        const size_t name = first_name(bytes + at, length - at);
        const litryn_font_opentype_holding held =
            litryn_font_opentype_family_holds(base, (const char *)bytes + at, name, scalar);
        const size_t f = held == LITRYN_FONT_OPENTYPE_NO_FAMILY
                             ? litryn_font_catalogue_find(bytes + at, name)
                             : SIZE_MAX;
        const bool text =
            f != SIZE_MAX && catalogue_families[f].kind != LITRYN_FONT_CATALOGUE_MATHS;
        if (held == LITRYN_FONT_OPENTYPE_HOLDS || (text && holds(f, scalar)))
        {
            return true;
        }
        named = named || text || held == LITRYN_FONT_OPENTYPE_LACKS;
        at += name + 1;
    }
    return !named &&
           litryn_font_opentype_family_holds(base, NULL, 0, scalar) != LITRYN_FONT_OPENTYPE_LACKS;
}

/* Whether some list lacks `scalar`, so text in it needs the release fallback for it: never for a
 * character that shows nothing by itself. */
static bool some_list_lacks(const litryn_font_opentype *base, const litryn_vector *lists,
                            litryn_u32 scalar)
{
    const unsigned char *at = lists->data;
    for (size_t i = 0; i < lists->length && !litryn_font_opentype_shows_nothing(scalar);)
    {
        size_t n;
        memcpy(&n, at + i, sizeof(n));
        if (!list_holds(base, at + i + sizeof(n), n, scalar))
        {
            return true;
        }
        i += sizeof(n) + n;
    }
    return false;
}

litryn_result litryn_font_catalogue_lists(litryn_allocator allocator,
                                          const litryn_publishing_view *graph, const char *family,
                                          size_t family_length, litryn_vector *lists)
{
    litryn_result r = litryn_vector_init(lists, allocator, 1, 1);
    r = r == LITRYN_OK && !litryn_publishing_style_sets(graph, graph->document_style,
                                                        LITRYN_PRESENTATION_FAMILY)
            ? add_list(lists, family, family_length)
            : r;
    asking of = {.graph = graph};
    for (const litryn_publishing_view *in; (in = next_asking(&of)) != NULL;)
    {
        /* A graph has each once: only a library's can be there. */
        for (size_t k = 0; r == LITRYN_OK && k < in->family_count; ++k)
        {
            const size_t length = strlen(in->families[k]);
            const bool there = in != graph && has_list(lists, in->families[k], length);
            r = there ? r : add_list(lists, in->families[k], length);
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(lists);
    }
    return r;
}

bool litryn_font_catalogue_lacked(const litryn_font_opentype *base, const litryn_vector *lists,
                                  litryn_u32 scalar)
{
    const litryn_u32 shown = shown_by(scalar);
    return shown && some_list_lacks(base, lists, shown);
}

litryn_result litryn_font_catalogue_fallback(litryn_allocator allocator,
                                             const litryn_font_opentype *base,
                                             const litryn_vector *lists,
                                             const litryn_source *document,
                                             const litryn_library_bank *bank, bool *named,
                                             litryn_font_catalogue_set *sets, bool *any)
{
    *any = false;
    if (sets)
    {
        memset(sets, 0, FAMILIES * sizeof(*sets));
    }
    const size_t bytes = 0x110000u / 8;
    scan s = {0};
    litryn_result r = LITRYN_OK;
    r = litryn_allocate(allocator, bytes, 1, (void **)&s.seen);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(s.seen, 0, bytes);
    r = scan_source(&s, document);
    for (size_t i = 0; r == LITRYN_OK && bank && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        if (r == LITRYN_OK && module)
        {
            r = scan_source(&s, litryn_library_module_view(module).source);
        }
    }
    /* Characters of a script first, then Common and Inherited ones (spaces, punctuation, marks),
     * which stay with the family of the text around them: one a family already chosen holds needs
     * no other. */
    for (int common = 0; r == LITRYN_OK && common < 2; ++common)
    {
        for (size_t byte = 0; byte < bytes; ++byte)
        {
            const unsigned seen = s.seen[byte];
            for (unsigned bit = 0; seen >> bit; ++bit)
            {
                const litryn_u32 scalar = (litryn_u32)(byte * 8 + bit);
                if (!(seen >> bit & 1u) || litryn_font_opentype_common(scalar) != (common != 0) ||
                    !some_list_lacks(base, lists, scalar))
                {
                    continue;
                }
                bool held = false;
                for (size_t f = 0; common && !held && f < FAMILIES; ++f)
                {
                    held = named[f] && catalogue_families[f].kind != LITRYN_FONT_CATALOGUE_MATHS &&
                           holds(f, scalar);
                }
                for (size_t f = 0; !held && f < FAMILIES; ++f)
                {
                    if (catalogue_families[f].kind == LITRYN_FONT_CATALOGUE_FALLBACK &&
                        holds(f, scalar))
                    {
                        /* A family a list names is the list's, not the fallback's. */
                        const bool fallback = !named[f] || (sets && sets[f].count);
                        *any = *any || !named[f];
                        named[f] = held = true;
                        if (sets && fallback && sets[f].count < LITRYN_FONT_CATALOGUE_SAMPLE)
                        {
                            sets[f].first[sets[f].count] = scalar;
                        }
                        if (sets && fallback)
                        {
                            ++sets[f].count;
                        }
                    }
                }
            }
        }
    }
    litryn_deallocate(allocator, s.seen, bytes, 1);
    return r;
}

static bool hex_equal(const unsigned char digest[32], const char *hex)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i)
    {
        if (hex[2 * i] != digits[digest[i] >> 4] || hex[2 * i + 1] != digits[digest[i] & 15])
        {
            return false;
        }
    }
    return true;
}

/* Whether slot i holds bytes an earlier slot of its family holds too (a collection's file). */
static bool shares(const litryn_font_resource *faces, size_t i)
{
    size_t family = 0;
    while (family + 1 < FAMILIES && catalogue_families[family + 1].first <= i)
    {
        ++family;
    }
    for (size_t k = catalogue_families[family].first; k < i; ++k)
    {
        if (faces[k].length && faces[k].bytes == faces[i].bytes)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_font_catalogue_read(litryn_allocator allocator, const char *directory,
                                         size_t family, litryn_font_resource *faces, size_t *failed)
{
    *failed = SIZE_MAX;
    if (!directory || family >= FAMILIES)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_font_catalogue_family *f = &catalogue_families[family];
    litryn_result r = LITRYN_OK;
    size_t read = 0;
    for (; r == LITRYN_OK && read < f->count; ++read)
    {
        const litryn_font_catalogue_face *face = &catalogue_faces[f->first + read];
        /* A collection's faces share its file's bytes, read once. */
        size_t shared = 0;
        while (shared < read && strcmp(catalogue_faces[f->first + shared].path, face->path))
        {
            ++shared;
        }
        if (shared < read)
        {
            faces[f->first + read] = faces[f->first + shared];
            faces[f->first + read].face_index = face->index;
            continue;
        }
        char path[4096];
        const int n = snprintf(path, sizeof(path), "%s/%s", directory, face->path);
        litryn_vector bytes = {0};
        unsigned char digest[32];
        r = n < 0 || (size_t)n >= sizeof(path)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_platform_read_file(allocator, path, face->bytes, &bytes, NULL);
        if (r == LITRYN_OK)
        {
            r = bytes.length == face->bytes &&
                        litryn_resource_digest(bytes.data, bytes.length, digest) == LITRYN_OK &&
                        hex_equal(digest, face->sha256)
                    ? litryn_vector_shrink_exact(&bytes)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&bytes);
            *failed = r == LITRYN_ERROR_OUT_OF_MEMORY ? SIZE_MAX : f->first + read;
            r = r == LITRYN_ERROR_OUT_OF_MEMORY ? r : LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        faces[f->first + read] = (litryn_font_resource){
            .bytes = bytes.data, .length = bytes.length, .face_index = face->index};
    }
    if (r != LITRYN_OK)
    {
        for (size_t i = read; i-- > 0;)
        {
            litryn_font_resource *slot = &faces[f->first + i];
            if (!shares(faces, f->first + i))
            {
                litryn_deallocate(allocator, (void *)slot->bytes, slot->length, 1);
            }
            *slot = (litryn_font_resource){0};
        }
    }
    return r;
}

void litryn_font_catalogue_release(litryn_allocator allocator, litryn_font_resource *faces)
{
    for (size_t i = FACES; faces && i-- > 0;)
    {
        if (faces[i].length && !shares(faces, i))
        {
            litryn_deallocate(allocator, (void *)faces[i].bytes, faces[i].length, 1);
        }
        faces[i] = (litryn_font_resource){0};
    }
}

/* Whether every face of a family is loaded. */
static bool loaded(const litryn_font_resource *faces, size_t family)
{
    const litryn_font_catalogue_family *f = &catalogue_families[family];
    for (size_t i = 0; i < f->count; ++i)
    {
        if (!faces[f->first + i].length)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_font_catalogue_provider(litryn_allocator allocator, litryn_u64 identity,
                                             const litryn_font_opentype *base, const bool *named,
                                             const litryn_font_resource *faces,
                                             litryn_font_resource math, litryn_font_opentype **out)
{
    const size_t given = base ? litryn_font_opentype_count(base) : 0;
    litryn_font_opentype_face *all = NULL;
    if (!given || given > SIZE_MAX / sizeof(*all) - FACES - 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = litryn_allocate(allocator, (given + FACES + 1) * sizeof(*all),
                                      _Alignof(litryn_font_opentype_face), (void **)&all);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t count = 0;
    for (; r == LITRYN_OK && count < given; ++count)
    {
        r = litryn_font_opentype_face_at(base, count, &all[count]);
    }
    for (size_t family = 0; named && faces && family < FAMILIES; ++family)
    {
        const litryn_font_catalogue_family *f = &catalogue_families[family];
        if (!named[family] || !loaded(faces, family))
        {
            continue;
        }
        for (size_t i = 0; i < f->count; ++i)
        {
            const litryn_font_catalogue_face *face = &catalogue_faces[f->first + i];
            all[count++] = (litryn_font_opentype_face){
                .family = f->name,
                .family_length = strlen(f->name),
                .weight = face->weight,
                .style = face->italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                .file = faces[f->first + i],
                .role = f->kind == LITRYN_FONT_CATALOGUE_MATHS      ? LITRYN_FONT_OPENTYPE_MATHS
                        : f->kind == LITRYN_FONT_CATALOGUE_FALLBACK ? LITRYN_FONT_OPENTYPE_FALLBACK
                                                                    : LITRYN_FONT_OPENTYPE_TEXT,
                .language = face->language};
        }
    }
    if (math.length)
    {
        all[count++] =
            (litryn_font_opentype_face){.family = LITRYN_MATH_RELEASE_FAMILY,
                                        .family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
                                        .weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
                                        .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                                        .file = math,
                                        .role = LITRYN_FONT_OPENTYPE_MATHS};
    }
    r = r == LITRYN_OK ? litryn_font_opentype_create_faces(
                             allocator, identity, all, count,
                             (litryn_font_resource_limits){SIZE_MAX, SIZE_MAX, SIZE_MAX}, out)
                       : r;
    litryn_deallocate(allocator, all, (given + FACES + 1) * sizeof(*all),
                      _Alignof(litryn_font_opentype_face));
    return r;
}
