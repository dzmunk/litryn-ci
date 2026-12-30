#include "document_languages.h"
#include "authored_value.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include <string.h>

typedef struct walk
{
    const litryn_authored_result *authored;
    const litryn_source *document;
    litryn_source_id id; /* The document's. */
    litryn_vector word;  /* The bytes last spelled, held and grown as values need. */
    litryn_document_language_fn found;
    void *user;
} walk;

/* The name of a node of one word, into w->word; no bytes where it has more. */
static litryn_result spelled(walk *w, litryn_authored_handle node)
{
    litryn_authored_name name;
    size_t segments = 0;
    litryn_authored_origin origin;
    w->word.length = 0;
    litryn_result r = litryn_authored_result_name(w->authored, node, &name);
    r = r == LITRYN_OK ? litryn_authored_result_name_segment_count(w->authored, name, &segments)
                       : r;
    if (r != LITRYN_OK || segments != 1)
    {
        return r;
    }
    r = litryn_authored_result_name_segment(w->authored, name, 0, &origin);
    r = r == LITRYN_OK ? litryn_vector_reserve(&w->word, origin.length ? origin.length : 1) : r;
    r = r == LITRYN_OK ? litryn_authored_result_copy_origin(w->authored, &origin, w->id,
                                                            w->document, w->word.data)
                       : r;
    w->word.length = r == LITRYN_OK ? origin.length : 0;
    return r;
}

/* Tells the language a `language` option's value writes, if it is a string or a name. */
static litryn_result value(walk *w, litryn_authored_handle node)
{
    litryn_authored_node_info n;
    bool valid = false;
    w->word.length = 0;
    litryn_result r = litryn_authored_result_node(w->authored, node, &n);
    if (r != LITRYN_OK || n.flags)
    {
        return r;
    }
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        size_t copied = 0;
        r = litryn_authored_decode_string(w->document, w->id, w->authored, node, NULL, &w->word,
                                          &copied, &valid);
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        r = spelled(w, node);
        valid = true;
    }
    return r == LITRYN_OK && valid && w->word.length
               ? w->found(w->user, w->word.data, w->word.length)
               : r;
}

/* Tells of node `at`, and leaves in `stack` the nodes it holds. */
static litryn_result visit(walk *w, litryn_authored_handle at, litryn_vector *stack)
{
    static const char option[] = "language";
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(w->authored, at, &n);
    if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_BINDING && n.entry_count == 1)
    {
        r = spelled(w, at);
        if (r == LITRYN_OK && w->word.length == sizeof(option) - 1 &&
            !memcmp(w->word.data, option, w->word.length))
        {
            litryn_authored_entry entry;
            r = litryn_authored_result_entry(w->authored, at, 0, &entry);
            return r == LITRYN_OK ? value(w, entry.target) : r;
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        r = litryn_authored_result_entry(w->authored, at, i, &entry);
        if (r == LITRYN_OK && litryn_authored_handle_is_valid(entry.target))
        {
            r = litryn_vector_append(stack, &entry.target, 1);
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        r = litryn_authored_result_child(w->authored, at, i, &child);
        r = r == LITRYN_OK ? litryn_vector_append(stack, &child, 1) : r;
    }
    return r;
}

/* The languages of a library's styles, read once when the library was. */
static litryn_result library(const litryn_library_module *module, litryn_document_language_fn found,
                             void *user)
{
    litryn_result r = LITRYN_OK;
    const litryn_library_view view =
        module ? litryn_library_module_view(module) : (litryn_library_view){0};
    for (size_t k = 0; r == LITRYN_OK && k < view.style_count; ++k)
    {
        for (size_t p = 0; r == LITRYN_OK && p < view.styles[k].typed_count; ++p)
        {
            const litryn_content_property *typed = &view.styles[k].typed[p];
            r = typed->kind == LITRYN_PRESENTATION_LANGUAGE
                    ? found(user, (const unsigned char *)typed->as.text.data, typed->as.text.length)
                    : r;
        }
    }
    return r;
}

litryn_result litryn_document_languages(litryn_allocator allocator,
                                        const litryn_authored_result *authored,
                                        const litryn_source *document,
                                        const litryn_library_bank *bank,
                                        litryn_document_language_fn found, void *user)
{
    walk w = {.authored = authored, .document = document, .found = found, .user = user};
    litryn_vector stack;
    litryn_result r = litryn_vector_init(&stack, allocator, sizeof(litryn_authored_handle),
                                         _Alignof(litryn_authored_handle));
    const litryn_result words = litryn_vector_init(&w.word, allocator, 1, 1);
    r = r != LITRYN_OK ? r : words;
    if (r == LITRYN_OK && authored)
    {
        litryn_authored_source_entry own;
        const litryn_authored_handle root = litryn_authored_result_root(authored);
        r = litryn_authored_result_source(authored, 0, &own);
        w.id = r == LITRYN_OK ? own.id : w.id;
        r = r == LITRYN_OK ? litryn_vector_append(&stack, &root, 1) : r;
    }
    /* Every node of the authored tree, each reached by its one ownership edge or as a child. */
    while (r == LITRYN_OK && stack.length)
    {
        const litryn_authored_handle at = ((litryn_authored_handle *)stack.data)[--stack.length];
        r = visit(&w, at, &stack);
    }
    litryn_vector_destroy(&stack);
    litryn_vector_destroy(&w.word);
    for (size_t i = 0; r == LITRYN_OK && bank && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        r = r == LITRYN_OK ? library(module, found, user) : r;
    }
    return r;
}
