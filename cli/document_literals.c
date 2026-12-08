#include "document_literals.h"
#include "litryn/vector.h"
#include <string.h>

/* The longest value read: a family name or language tag is far shorter. */
#define LITERAL_BYTES 256u

/* The source an origin of the document's authored result lies in: the document's own, or an
 * included file's in the project's bank. */
static const litryn_source *origin_source(const litryn_source *document,
                                          const litryn_library_bank *bank,
                                          const litryn_authored_result *authored,
                                          const litryn_authored_origin *origin,
                                          litryn_source_id *id)
{
    litryn_authored_source_entry entry;
    if (litryn_authored_result_source(authored, origin->source_entry, &entry) != LITRYN_OK)
    {
        return NULL;
    }
    *id = entry.id;
    for (size_t i = 0; bank && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        if (litryn_library_bank_at(bank, i, &path, &module) == LITRYN_OK && module)
        {
            const litryn_library_view view = litryn_library_module_view(module);
            if (litryn_source_id_equal(view.source_id, entry.id))
            {
                return view.source;
            }
        }
    }
    return document;
}

typedef struct walk
{
    const litryn_authored_result *authored;
    const litryn_source *document;
    const litryn_library_bank *bank;
    const litryn_document_literal_kind *kinds;
    size_t count;
} walk;

/* The bytes an origin spells, when it fits `out`. */
static bool spelled(const walk *w, const litryn_authored_origin *origin, unsigned char *out)
{
    litryn_source_id id;
    const litryn_source *source =
        origin->length <= LITERAL_BYTES
            ? origin_source(w->document, w->bank, w->authored, origin, &id)
            : NULL;
    return source &&
           litryn_authored_result_copy_origin(w->authored, origin, id, source, out) == LITRYN_OK;
}

/* Which kind a binding names, as `count` when none. */
static litryn_result binding_kind(const walk *w, litryn_authored_handle binding, size_t *out)
{
    *out = w->count;
    litryn_authored_name name;
    size_t segments = 0;
    litryn_authored_origin origin;
    litryn_result r = litryn_authored_result_name(w->authored, binding, &name);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_name_segment_count(w->authored, name, &segments);
    }
    if (r != LITRYN_OK || segments != 1)
    {
        return r;
    }
    r = litryn_authored_result_name_segment(w->authored, name, 0, &origin);
    unsigned char word[LITERAL_BYTES];
    if (r != LITRYN_OK || !spelled(w, &origin, word))
    {
        return r;
    }
    for (size_t k = 0; k < w->count; ++k)
    {
        if (strlen(w->kinds[k].name) == origin.length &&
            !memcmp(w->kinds[k].name, word, origin.length))
        {
            *out = k;
        }
    }
    return LITRYN_OK;
}

/* A value's bytes when it is literal: a string without escapes, or a name; *length is zero
 * otherwise. */
static litryn_result literal(const walk *w, litryn_authored_handle node,
                             unsigned char bytes[LITERAL_BYTES], size_t *length)
{
    *length = 0;
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(w->authored, node, &n);
    litryn_authored_origin origin = {0};
    bool literal = false;
    if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_STRING_LITERAL && !n.flags)
    {
        size_t count = 0;
        litryn_authored_string_fragment fragment;
        r = litryn_authored_result_string_fragment_count(w->authored, node, &count);
        if (r == LITRYN_OK && count == 1)
        {
            r = litryn_authored_result_string_fragment(w->authored, node, 0, &fragment);
            literal = r == LITRYN_OK && fragment.kind == LITRYN_AUTHORED_STRING_LITERAL_BYTES;
            origin = fragment.origin;
        }
    }
    else if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_SYMBOL && !n.flags)
    {
        litryn_authored_name name;
        size_t segments = 0;
        r = litryn_authored_result_name(w->authored, node, &name);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_name_segment_count(w->authored, name, &segments);
        }
        if (r == LITRYN_OK && segments == 1)
        {
            r = litryn_authored_result_name_segment(w->authored, name, 0, &origin);
            literal = r == LITRYN_OK;
        }
    }
    if (r == LITRYN_OK && literal && spelled(w, &origin, bytes))
    {
        *length = origin.length;
    }
    return r;
}

/* A binding's value when it is literal, or a list's literal entries as one value, joined by
 * LITRYN_FONT_FAMILY_SEPARATOR as typography keeps a `font-family` list. */
static litryn_result value(const walk *w, litryn_authored_handle node, size_t kind,
                           litryn_document_literal_fn found, void *user)
{
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(w->authored, node, &n);
    unsigned char bytes[LITERAL_BYTES];
    size_t length = 0;
    if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_SEQUENCE)
    {
        unsigned char list[LITERAL_BYTES * 4];
        size_t joined = 0;
        for (size_t i = 0; r == LITRYN_OK && i < n.entry_count; ++i)
        {
            litryn_authored_entry entry;
            r = litryn_authored_result_entry(w->authored, node, i, &entry);
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(entry.target))
            {
                r = literal(w, entry.target, bytes, &length);
            }
            if (r == LITRYN_OK && length && joined + !!joined + length <= sizeof(list))
            {
                if (joined)
                {
                    list[joined++] = LITRYN_FONT_FAMILY_SEPARATOR;
                }
                memcpy(list + joined, bytes, length);
                joined += length;
            }
        }
        return r == LITRYN_OK && joined ? found(user, kind, list, joined) : r;
    }
    r = r == LITRYN_OK ? literal(w, node, bytes, &length) : r;
    return r == LITRYN_OK && length ? found(user, kind, bytes, length) : r;
}

litryn_result litryn_document_literals(litryn_allocator allocator,
                                       const litryn_authored_result *authored,
                                       const litryn_source *document,
                                       const litryn_library_bank *bank,
                                       const litryn_document_literal_kind *kinds, size_t count,
                                       litryn_document_literal_fn found, void *user)
{
    const walk w = {authored, document, bank, kinds, count};
    litryn_vector stack;
    litryn_result r = litryn_vector_init(&stack, allocator, sizeof(litryn_authored_handle),
                                         _Alignof(litryn_authored_handle));
    if (r == LITRYN_OK && authored)
    {
        const litryn_authored_handle root = litryn_authored_result_root(authored);
        r = litryn_vector_append(&stack, &root, 1);
    }
    /* Every node of the authored tree, each reached by its one ownership edge or as a child. */
    while (r == LITRYN_OK && stack.length)
    {
        const litryn_authored_handle node = ((litryn_authored_handle *)stack.data)[--stack.length];
        litryn_authored_node_info n;
        r = litryn_authored_result_node(authored, node, &n);
        size_t kind = count;
        if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_BINDING && n.entry_count == 1)
        {
            r = binding_kind(&w, node, &kind);
        }
        if (r == LITRYN_OK && kind < count)
        {
            litryn_authored_entry entry;
            r = litryn_authored_result_entry(authored, node, 0, &entry);
            if (r == LITRYN_OK)
            {
                r = value(&w, entry.target, kind, found, user);
            }
            continue;
        }
        for (size_t i = 0; r == LITRYN_OK && i < n.entry_count; ++i)
        {
            litryn_authored_entry entry;
            r = litryn_authored_result_entry(authored, node, i, &entry);
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(entry.target))
            {
                r = litryn_vector_append(&stack, &entry.target, 1);
            }
        }
        for (size_t i = 0; r == LITRYN_OK && i < n.child_count; ++i)
        {
            litryn_authored_handle child;
            r = litryn_authored_result_child(authored, node, i, &child);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&stack, &child, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    /* And each project library's style values, read once when the library was. */
    for (size_t i = 0; r == LITRYN_OK && bank && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        const litryn_library_view view = r == LITRYN_OK && module
                                             ? litryn_library_module_view(module)
                                             : (litryn_library_view){0};
        for (size_t k = 0; r == LITRYN_OK && k < view.style_count; ++k)
        {
            for (size_t p = 0; r == LITRYN_OK && p < view.styles[k].typed_count; ++p)
            {
                const litryn_content_property *typed = &view.styles[k].typed[p];
                for (size_t c = 0; r == LITRYN_OK && c < count; ++c)
                {
                    if (typed->kind == kinds[c].kind)
                    {
                        r = found(user, c, (const unsigned char *)typed->as.text.data,
                                  typed->as.text.length);
                    }
                }
            }
        }
    }
    return r;
}
