#include "font_catalogue.h"
#include "document_literals.h"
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

typedef struct naming
{
    const litryn_publishing_view *declared;
    bool *named, any;
} naming;

static void name_one(naming *n, const unsigned char *bytes, size_t length)
{
    const size_t family = litryn_font_catalogue_find(bytes, length);
    if (family == SIZE_MAX)
    {
        return;
    }
    /* A family a document declares is the declaration's faces, the catalogue's name or not. */
    for (size_t i = 0; n->declared && i < n->declared->font_count; ++i)
    {
        if (n->declared->fonts[i].family_length == length &&
            !memcmp(n->declared->fonts[i].family, bytes, length))
        {
            return;
        }
    }
    n->named[family] = n->any = true;
}

/* A literal family, or a library's `font-family` list (LITRYN_FONT_FAMILY_SEPARATOR): each name. */
static litryn_result family_named(void *user, size_t kind, const unsigned char *bytes,
                                  size_t length)
{
    (void)kind;
    for (size_t at = 0; at < length;)
    {
        const unsigned char *end = memchr(bytes + at, LITRYN_FONT_FAMILY_SEPARATOR, length - at);
        const size_t name = end ? (size_t)(end - (bytes + at)) : length - at;
        name_one(user, bytes + at, name);
        at += name + 1;
    }
    return LITRYN_OK;
}

/* How much of `verb` the bytes read so far end with, or all of it once they held it. */
static litryn_result verb_bytes(void *user, const unsigned char *bytes, size_t length)
{
    size_t *matched = user;
    for (size_t i = 0; i < length && *matched < 4; ++i)
    {
        *matched =
            bytes[i] == (unsigned char)"verb"[*matched] ? *matched + 1 : (size_t)(bytes[i] == 'v');
    }
    return LITRYN_OK;
}

/* Whether a file, or one it includes, has code: a `\verb` or `\verbatim` with a body, or Lua whose
 * text has `verb`, as `doc.verb` and `doc.verbatim` do. */
static litryn_result has_code(const litryn_authored_result *authored, const litryn_source *source,
                              const litryn_library_bank *bank, bool *code)
{
    for (litryn_authored_handle h = litryn_authored_handle_null();
         source && !*code && litryn_authored_result_next_node(authored, &h);)
    {
        litryn_authored_node_info info;
        litryn_authored_construct_info construct = {0};
        litryn_result r = litryn_authored_result_node(authored, h, &info);
        if (r == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            r = litryn_authored_result_construct(authored, h, &construct);
            *code = info.entry_count && (construct.core_form == LITRYN_AUTHORED_CORE_CODE ||
                                         construct.core_form == LITRYN_AUTHORED_CORE_LISTING);
        }
        for (size_t k = 0; r == LITRYN_OK && !*code && k < info.origin_count; ++k)
        {
            litryn_authored_origin at;
            r = litryn_authored_result_origin(authored, h, k, &at);
            if (r == LITRYN_OK && at.length &&
                (info.kind == LITRYN_AUTHORED_LUA || at.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY))
            {
                size_t matched = 0;
                litryn_source_id id;
                const litryn_source *own =
                    litryn_document_origin_source(source, bank, authored, &at, &id);
                r = own ? litryn_source_visit(own, litryn_source_revision(own), at.start, at.length,
                                              verb_bytes, &matched)
                        : LITRYN_ERROR_INVALID_ARGUMENT;
                *code = matched == 4;
            }
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_font_catalogue_code(const litryn_authored_result *authored,
                                         const litryn_source *document,
                                         const litryn_library_bank *bank, bool *written)
{
    *written = false;
    litryn_result r = has_code(authored, document, bank, written);
    for (size_t i = 0; r == LITRYN_OK && !*written && bank && i < litryn_library_bank_count(bank);
         ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        if (r == LITRYN_OK && module)
        {
            const litryn_library_view view = litryn_library_module_view(module);
            r = has_code(view.authored, view.source, bank, written);
        }
    }
    return r;
}

/* The kinds the held literals are of: a `font-family` (FAMILY_LITERAL) and a `math-font`. */
static const litryn_document_literal_kind font_kinds[] = {
    {"font-family", LITRYN_PRESENTATION_FAMILY},
    {"math-font", LITRYN_PRESENTATION_MATH_FONT}};

enum
{
    FAMILY_LITERAL = 0
};

/* One literal held: its kind, its length and its bytes. */
static litryn_result hold_literal(void *user, size_t kind, const unsigned char *bytes,
                                  size_t length)
{
    litryn_vector *held = user;
    const size_t head[2] = {kind, length};
    litryn_result r = litryn_vector_append(held, head, sizeof(head));
    return r == LITRYN_OK ? litryn_vector_append(held, bytes, length) : r;
}

/* Each held literal in order: kind, bytes and length; false after the last. */
static bool next_literal(const litryn_vector *held, size_t *at, size_t *kind,
                         const unsigned char **bytes, size_t *length)
{
    size_t head[2];
    if (*at + sizeof(head) > held->length)
    {
        return false;
    }
    memcpy(head, (const unsigned char *)held->data + *at, sizeof(head));
    *kind = head[0];
    *length = head[1];
    *bytes = (const unsigned char *)held->data + *at + sizeof(head);
    *at += sizeof(head) + head[1];
    return true;
}

litryn_result litryn_font_catalogue_literals(litryn_allocator allocator,
                                             const litryn_authored_result *authored,
                                             const litryn_source *document,
                                             const litryn_library_bank *bank, litryn_vector *held)
{
    litryn_result r = litryn_vector_init(held, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_document_literals(allocator, authored, document, bank, font_kinds,
                                                  2, hold_literal, held)
                       : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(held);
    }
    return r;
}

litryn_result litryn_font_catalogue_literals_may_hold(const litryn_authored_result *authored,
                                                      const litryn_authored_handle *roots,
                                                      size_t root_count, litryn_vector *stack,
                                                      bool *may)
{
    return litryn_document_literals_may_hold(authored, font_kinds, 2, roots, root_count, stack,
                                             may);
}

void litryn_font_catalogue_named_from(const litryn_vector *held, bool written,
                                      const litryn_publishing_view *declared, const char *code,
                                      bool *named, bool *any)
{
    memset(named, 0, FAMILIES * sizeof(*named));
    naming n = {declared, named, false};
    size_t at = 0;
    size_t kind;
    const unsigned char *bytes;
    size_t length;
    while (next_literal(held, &at, &kind, &bytes, &length))
    {
        (void)family_named(&n, kind, bytes, length);
    }
    if (code && written)
    {
        name_one(&n, (const unsigned char *)code, strlen(code));
    }
    *any = n.any;
}

litryn_result litryn_font_catalogue_named(litryn_allocator allocator,
                                          const litryn_authored_result *authored,
                                          const litryn_source *document,
                                          const litryn_library_bank *bank,
                                          const litryn_publishing_view *declared, const char *code,
                                          bool *named, bool *any)
{
    litryn_vector held;
    litryn_result r = litryn_font_catalogue_literals(allocator, authored, document, bank, &held);
    if (r != LITRYN_OK)
    {
        return r;
    }
    bool written = false;
    r = code ? litryn_font_catalogue_code(authored, document, bank, &written) : LITRYN_OK;
    if (r == LITRYN_OK)
    {
        litryn_font_catalogue_named_from(&held, written, declared, code, named, any);
    }
    litryn_vector_destroy(&held);
    return r;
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

/* A `font-family` list joins the lists, as bytes, length first, unless one of the same bytes is
 * there. */
static litryn_result add_list(litryn_vector *lists, const unsigned char *bytes, size_t length)
{
    const unsigned char *at = lists->data;
    for (size_t i = 0; i < lists->length;)
    {
        size_t n;
        memcpy(&n, at + i, sizeof(n));
        if (n == length && !memcmp(at + i + sizeof(n), bytes, n))
        {
            return LITRYN_OK;
        }
        i += sizeof(n) + n;
    }
    litryn_result r = litryn_vector_append(lists, &length, sizeof(length));
    return r == LITRYN_OK ? litryn_vector_append(lists, bytes, length) : r;
}

/* Whether a family of the list has a face holding `scalar`: the provider's of that name, else the
 * catalogue's text family; a name neither has holds it, since it is a missing font anyway. */
static bool list_holds(const litryn_font_opentype *base, const unsigned char *bytes, size_t length,
                       litryn_u32 scalar)
{
    for (size_t at = 0; at < length;)
    {
        const unsigned char *end = memchr(bytes + at, LITRYN_FONT_FAMILY_SEPARATOR, length - at);
        const size_t name = end ? (size_t)(end - (bytes + at)) : length - at;
        const int held =
            litryn_font_opentype_family_holds(base, (const char *)bytes + at, name, scalar);
        const size_t f = held < 0 ? litryn_font_catalogue_find(bytes + at, name) : SIZE_MAX;
        if (held > 0 || (held < 0 && f == SIZE_MAX) ||
            (f != SIZE_MAX && catalogue_families[f].kind != LITRYN_FONT_CATALOGUE_MATHS &&
             holds(f, scalar)))
        {
            return true;
        }
        at += name + 1;
    }
    return false;
}

/* Whether some list lacks `scalar`, so text in it needs the release fallback for it. */
static bool some_list_lacks(const litryn_font_opentype *base, const litryn_vector *lists,
                            litryn_u32 scalar)
{
    const unsigned char *at = lists->data;
    for (size_t i = 0; i < lists->length;)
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

litryn_result litryn_font_catalogue_lists_from(litryn_allocator allocator,
                                               const litryn_vector *held, const char *family,
                                               size_t family_length, litryn_vector *lists)
{
    litryn_result r = litryn_vector_init(lists, allocator, 1, 1);
    r = r == LITRYN_OK ? add_list(lists, (const unsigned char *)family, family_length) : r;
    size_t at = 0;
    size_t kind;
    const unsigned char *bytes;
    size_t length;
    while (r == LITRYN_OK && next_literal(held, &at, &kind, &bytes, &length))
    {
        r = kind == FAMILY_LITERAL ? add_list(lists, bytes, length) : r;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(lists);
    }
    return r;
}

static litryn_result document_lists(litryn_allocator allocator,
                                    const litryn_authored_result *authored, const char *family,
                                    size_t family_length, const litryn_source *document,
                                    const litryn_library_bank *bank, litryn_vector *lists)
{
    litryn_vector held;
    litryn_result r = litryn_font_catalogue_literals(allocator, authored, document, bank, &held);
    if (r == LITRYN_OK)
    {
        r = litryn_font_catalogue_lists_from(allocator, &held, family, family_length, lists);
        litryn_vector_destroy(&held);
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
                                             const litryn_authored_result *authored,
                                             const litryn_font_opentype *base, const char *family,
                                             size_t family_length, const litryn_source *document,
                                             const litryn_library_bank *bank, bool *named,
                                             litryn_font_catalogue_set *sets, bool *any)
{
    litryn_vector lists = {0};
    litryn_result r =
        document_lists(allocator, authored, family, family_length, document, bank, &lists);
    if (r == LITRYN_OK)
    {
        r = litryn_font_catalogue_fallback_of(allocator, base, &lists, document, bank, named, sets,
                                              any);
        litryn_vector_destroy(&lists);
    }
    return r;
}

litryn_result litryn_font_catalogue_fallback_of(litryn_allocator allocator,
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
    litryn_font_opentype_face more[FACES + 1];
    size_t count = 0;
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
            more[count++] = (litryn_font_opentype_face){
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
        more[count++] =
            (litryn_font_opentype_face){.family = LITRYN_MATH_RELEASE_FAMILY,
                                        .family_length = sizeof(LITRYN_MATH_RELEASE_FAMILY) - 1,
                                        .weight = LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
                                        .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
                                        .file = math,
                                        .role = LITRYN_FONT_OPENTYPE_MATHS};
    }
    return litryn_font_opentype_with_faces(allocator, identity, base, more, count, out);
}
