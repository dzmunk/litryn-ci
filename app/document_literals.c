#include "document_literals.h"
#include "litryn/vector.h"
#include <string.h>

const litryn_source *litryn_document_origin_source(const litryn_source *document,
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
    litryn_vector word; /* The bytes last spelled, held and grown as values need. */
    litryn_vector list; /* A list's literal entries joined. */
} walk;

/* The bytes an origin spells, into w->word; *ok false when they cannot be read. */
static litryn_result spelled(walk *w, const litryn_authored_origin *origin, bool *ok)
{
    *ok = false;
    litryn_source_id id;
    const litryn_source *source =
        litryn_document_origin_source(w->document, w->bank, w->authored, origin, &id);
    if (!source)
    {
        return LITRYN_OK;
    }
    w->word.length = 0;
    const litryn_result r = litryn_vector_reserve(&w->word, origin->length ? origin->length : 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *ok = litryn_authored_result_copy_origin(w->authored, origin, id, source, w->word.data) ==
          LITRYN_OK;
    w->word.length = *ok ? origin->length : 0;
    return LITRYN_OK;
}

/* Which kind a binding names, as `count` when none. */
static litryn_result binding_kind(walk *w, litryn_authored_handle binding, size_t *out)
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
    bool ok = false;
    r = r == LITRYN_OK ? spelled(w, &origin, &ok) : r;
    if (r != LITRYN_OK || !ok)
    {
        return r;
    }
    for (size_t k = 0; k < w->count; ++k)
    {
        if (strlen(w->kinds[k].name) == origin.length &&
            (!origin.length || !memcmp(w->kinds[k].name, w->word.data, origin.length)))
        {
            *out = k;
        }
    }
    return LITRYN_OK;
}

/* A value's bytes when it is literal, a string without escapes or a name, in w->word, of any
 * length; *length is zero otherwise. */
static litryn_result literal(walk *w, litryn_authored_handle node, size_t *length)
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
    bool ok = false;
    r = r == LITRYN_OK && literal ? spelled(w, &origin, &ok) : r;
    *length = ok ? origin.length : 0;
    return r;
}

/* A binding's value when it is literal, or a list's literal entries as one value, joined by
 * LITRYN_FONT_FAMILY_SEPARATOR as typography keeps a `font-family` list. */
static litryn_result value(walk *w, litryn_authored_handle node, size_t kind,
                           litryn_document_literal_fn found, void *user)
{
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(w->authored, node, &n);
    size_t length = 0;
    if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_SEQUENCE)
    {
        w->list.length = 0;
        for (size_t i = 0; r == LITRYN_OK && i < n.entry_count; ++i)
        {
            litryn_authored_entry entry;
            length = 0;
            r = litryn_authored_result_entry(w->authored, node, i, &entry);
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(entry.target))
            {
                r = literal(w, entry.target, &length);
            }
            if (r == LITRYN_OK && length && w->list.length)
            {
                const unsigned char separator = LITRYN_FONT_FAMILY_SEPARATOR;
                r = litryn_vector_append(&w->list, &separator, 1);
            }
            if (r == LITRYN_OK && length)
            {
                r = litryn_vector_append(&w->list, w->word.data, length);
            }
        }
        return r == LITRYN_OK && w->list.length ? found(user, kind, w->list.data, w->list.length)
                                                : r;
    }
    r = r == LITRYN_OK ? literal(w, node, &length) : r;
    return r == LITRYN_OK && length ? found(user, kind, w->word.data, length) : r;
}

litryn_result litryn_document_literals(litryn_allocator allocator,
                                       const litryn_authored_result *authored,
                                       const litryn_source *document,
                                       const litryn_library_bank *bank,
                                       const litryn_document_literal_kind *kinds, size_t count,
                                       litryn_document_literal_fn found, void *user)
{
    walk w = {authored, document, bank, kinds, count, {0}, {0}};
    litryn_vector stack;
    litryn_result r = litryn_vector_init(&stack, allocator, sizeof(litryn_authored_handle),
                                         _Alignof(litryn_authored_handle));
    const litryn_result words = litryn_vector_init(&w.word, allocator, 1, 1);
    const litryn_result lists = litryn_vector_init(&w.list, allocator, 1, 1);
    r = r != LITRYN_OK ? r : words != LITRYN_OK ? words : lists;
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
    litryn_vector_destroy(&w.word);
    litryn_vector_destroy(&w.list);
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

litryn_result litryn_document_literals_may_hold(const litryn_authored_result *authored,
                                                const litryn_document_literal_kind *kinds,
                                                size_t count, const litryn_authored_handle *roots,
                                                size_t root_count, litryn_vector *stack, bool *may)
{
    *may = false;
    stack->length = 0;
    litryn_result r = litryn_vector_append(stack, roots, root_count);
    while (r == LITRYN_OK && stack->length && !*may)
    {
        const litryn_authored_handle node =
            ((litryn_authored_handle *)stack->data)[--stack->length];
        litryn_authored_node_info n;
        r = litryn_authored_result_node(authored, node, &n);
        if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_BINDING)
        {
            litryn_authored_name name;
            size_t segments = 0;
            litryn_authored_origin origin;
            r = litryn_authored_result_name(authored, node, &name);
            r = r == LITRYN_OK
                    ? litryn_authored_result_name_segment_count(authored, name, &segments)
                    : r;
            if (r == LITRYN_OK && segments == 1)
            {
                r = litryn_authored_result_name_segment(authored, name, 0, &origin);
                for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
                {
                    *may = *may || origin.length == strlen(kinds[k].name);
                }
            }
        }
        for (size_t i = 0; r == LITRYN_OK && i < n.entry_count; ++i)
        {
            litryn_authored_entry entry;
            r = litryn_authored_result_entry(authored, node, i, &entry);
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(entry.target))
            {
                r = litryn_vector_append(stack, &entry.target, 1);
            }
        }
        for (size_t i = 0; r == LITRYN_OK && i < n.child_count; ++i)
        {
            litryn_authored_handle child;
            r = litryn_authored_result_child(authored, node, i, &child);
            r = r == LITRYN_OK ? litryn_vector_append(stack, &child, 1) : r;
        }
    }
    return r;
}
