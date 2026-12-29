#include "syntax_surroundings.h"
#include "syntax_internal.h"

static litryn_result state(litryn_vector *out, size_t entry, size_t parent)
{
    const litryn_syntax_surrounding node = {
        .entry = entry, .parent = parent, .last = LITRYN_SYNTAX_NONE};
    return litryn_vector_append(out, &node, 1);
}

/* What says which call, option or argument the node stated at `place` is: its name, and an
 * argument list's arguments before record `end`, each with its name. */
static litryn_result state_names(const litryn_syntax_tree *tree, litryn_vector *out, size_t place,
                                 size_t end)
{
    const size_t entry = ((const litryn_syntax_surrounding *)out->data)[place].entry;
    const litryn_syntax_record *node = litryn_syntax_record_at(tree, entry);
    const bool list = node->as.node.kind == LITRYN_SYNTAX_ARGUMENTS;
    litryn_result result = LITRYN_OK;
    for (size_t child = entry + 1 + node->as.node.metadata; result == LITRYN_OK && child < end;)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(tree, child);
        const litryn_syntax_kind kind = record->as.node.kind;
        const size_t next = child + record->as.node.entries;
        if (kind == LITRYN_SYNTAX_NAME || kind == LITRYN_SYNTAX_QUALIFIED_NAME ||
            (list && (kind == LITRYN_SYNTAX_BINDING || kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT)))
        {
            const size_t at = out->length;
            result = state(out, child, place);
            result = result == LITRYN_OK ? state_names(tree, out, at, next) : result;
        }
        child = next;
    }
    return result;
}

litryn_result litryn_syntax_surroundings(const litryn_syntax_tree *tree, size_t owner,
                                         litryn_vector *out)
{
    litryn_vector path = {0};
    litryn_result result =
        litryn_vector_init(&path, out->allocator, sizeof(size_t), _Alignof(size_t));
    for (size_t entry = owner; result == LITRYN_OK && entry != LITRYN_SYNTAX_NONE;
         entry = litryn_syntax_parent_entry(tree, entry))
    {
        result = litryn_vector_append(&path, &entry, 1);
    }
    size_t parent = LITRYN_SYNTAX_NONE;
    for (size_t i = path.length; result == LITRYN_OK && i-- > 0;)
    {
        const size_t entry = ((const size_t *)path.data)[i];
        const litryn_syntax_kind kind = litryn_syntax_record_at(tree, entry)->as.node.kind;
        const size_t place = out->length;
        result = state(out, entry, parent);
        if (result == LITRYN_OK && i != 0 &&
            (kind == LITRYN_SYNTAX_CONSTRUCT || kind == LITRYN_SYNTAX_ARGUMENTS ||
             kind == LITRYN_SYNTAX_BINDING))
        {
            result = state_names(tree, out, place, ((const size_t *)path.data)[i - 1]);
        }
        parent = place;
    }
    litryn_vector_destroy(&path);
    return result;
}
