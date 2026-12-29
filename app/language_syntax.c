#include "language_syntax.h"
#include "command_names.h"
#include <string.h>

size_t litryn_language_child(const litryn_syntax_tree *syntax, size_t node)
{
    size_t child = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_first_child(syntax, node, &child) == LITRYN_OK ? child
                                                                             : LITRYN_SYNTAX_NONE;
}

size_t litryn_language_after(const litryn_syntax_tree *syntax, size_t node)
{
    size_t next = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_next_sibling(syntax, node, &next) == LITRYN_OK ? next
                                                                             : LITRYN_SYNTAX_NONE;
}

bool litryn_language_call_of(const litryn_syntax_tree *syntax, size_t node,
                             litryn_language_call *out)
{
    litryn_syntax_node_info info;
    if (litryn_syntax_tree_node(syntax, node, &info) != LITRYN_OK ||
        info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return false;
    }
    litryn_language_call call = {.node = node,
                                 .whole = {info.start, info.length},
                                 .arguments = LITRYN_SYNTAX_NONE,
                                 .body = LITRYN_SYNTAX_NONE};
    for (size_t child = litryn_language_child(syntax, node);
         litryn_syntax_tree_node(syntax, child, &info) == LITRYN_OK;
         child = litryn_language_after(syntax, child))
    {
        if (info.kind == LITRYN_SYNTAX_QUALIFIED_NAME && !call.name.length)
        {
            call.name = (litryn_language_bytes){info.start, info.length};
        }
        else if (info.kind == LITRYN_SYNTAX_ARGUMENTS && call.arguments == LITRYN_SYNTAX_NONE)
        {
            call.arguments = child;
        }
        else if ((info.kind == LITRYN_SYNTAX_CONTENT || info.kind == LITRYN_SYNTAX_LITERAL ||
                  info.kind == LITRYN_SYNTAX_LUA_BODY) &&
                 call.body == LITRYN_SYNTAX_NONE)
        {
            call.body = child;
        }
    }
    *out = call;
    return true;
}

litryn_language_calls litryn_language_calls_in(const litryn_syntax_tree *syntax, size_t owner)
{
    return (litryn_language_calls){syntax, litryn_language_child(syntax, owner),
                                   LITRYN_SYNTAX_NONE};
}

bool litryn_language_next_call(litryn_language_calls *c, litryn_language_call *out)
{
    while (c->held != LITRYN_SYNTAX_NONE || c->child != LITRYN_SYNTAX_NONE)
    {
        const bool inner = c->held != LITRYN_SYNTAX_NONE;
        const size_t node = inner ? c->held : c->child;
        *(inner ? &c->held : &c->child) = litryn_language_after(c->syntax, node);
        litryn_syntax_node_info info;
        if (litryn_language_call_of(c->syntax, node, out))
        {
            return true;
        }
        if (!inner && litryn_syntax_tree_node(c->syntax, node, &info) == LITRYN_OK &&
            (info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
             info.kind == LITRYN_SYNTAX_PARAGRAPH))
        {
            c->held = litryn_language_child(c->syntax, node);
        }
    }
    return false;
}

size_t litryn_language_given(const litryn_syntax_tree *syntax, size_t entry)
{
    size_t value = LITRYN_SYNTAX_NONE;
    litryn_syntax_node_info info;
    for (size_t child = litryn_language_child(syntax, entry);
         litryn_syntax_tree_node(syntax, child, &info) == LITRYN_OK;
         child = litryn_language_after(syntax, child))
    {
        if (info.kind != LITRYN_SYNTAX_NAME && info.kind != LITRYN_SYNTAX_TOKEN &&
            info.kind != LITRYN_SYNTAX_TRIVIA && info.kind != LITRYN_SYNTAX_COMMENT)
        {
            value = child;
        }
    }
    return value;
}

size_t litryn_language_entry(const litryn_source *source, const litryn_syntax_tree *syntax,
                             size_t list, const char *name, size_t but)
{
    litryn_syntax_node_info info;
    litryn_syntax_node_info label;
    size_t child = litryn_language_child(syntax, list);
    while (
        litryn_syntax_tree_node(syntax, child, &info) == LITRYN_OK &&
        (info.kind != LITRYN_SYNTAX_BINDING ||
         litryn_syntax_tree_node(syntax, litryn_language_child(syntax, child), &label) !=
             LITRYN_OK ||
         label.start == but ||
         !litryn_language_spells(source, (litryn_language_bytes){label.start, label.length}, name)))
    {
        child = litryn_language_after(syntax, child);
    }
    return child;
}

litryn_language_bytes litryn_language_value(const litryn_source *source,
                                            const litryn_syntax_tree *syntax,
                                            const litryn_language_call *call, const char *name)
{
    const bool subject = !name;
    const litryn_built_in_command *command =
        subject ? litryn_language_built_in(source, call->name) : NULL;
    name = command ? command->subject : name;
    litryn_syntax_node_info info;
    size_t first = subject ? litryn_language_child(syntax, call->arguments) : LITRYN_SYNTAX_NONE;
    while (litryn_syntax_tree_node(syntax, first, &info) == LITRYN_OK &&
           info.kind != LITRYN_SYNTAX_BINDING)
    {
        if (info.kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT)
        {
            return (litryn_language_bytes){info.start, info.length};
        }
        first = litryn_language_after(syntax, first);
    }
    const size_t entry =
        name && name[0] ? litryn_language_entry(source, syntax, call->arguments, name, SIZE_MAX)
                        : LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_node(syntax, litryn_language_given(syntax, entry), &info) == LITRYN_OK
               ? (litryn_language_bytes){info.start, info.length}
               : (litryn_language_bytes){0};
}

litryn_language_bytes litryn_language_unquoted(const litryn_source *source,
                                               litryn_language_bytes value)
{
    return value.length > 1 &&
                   litryn_language_spells(source, (litryn_language_bytes){value.start, 1}, "\"")
               ? (litryn_language_bytes){value.start + 1, value.length - 2}
               : value;
}

litryn_language_bytes litryn_language_path_named(const litryn_source *source,
                                                 const litryn_syntax_tree *syntax,
                                                 const litryn_language_call *call, bool *include)
{
    *include = litryn_language_spells(source, call->name, "include");
    const litryn_language_bytes value =
        *include || litryn_language_spells(source, call->name, "use")
            ? litryn_language_value(source, syntax, call, *include ? NULL : "file")
            : (litryn_language_bytes){0};
    const litryn_language_bytes path = litryn_language_unquoted(source, value);
    return path.length < value.length ? path : (litryn_language_bytes){0};
}

const litryn_built_in_command *litryn_language_built_in(const litryn_source *source,
                                                        litryn_language_bytes name)
{
    char spelled[LITRYN_COMMAND_NAME_BYTES];
    return name.length <= sizeof(spelled) &&
                   litryn_source_copy(source, litryn_source_revision(source), name.start,
                                      name.length, spelled) == LITRYN_OK
               ? litryn_command_find((const unsigned char *)spelled, name.length)
               : NULL;
}

litryn_result litryn_language_spell(const litryn_source *source, litryn_language_bytes bytes,
                                    litryn_spelling *out)
{
    char *spelled = NULL;
    const litryn_result r = litryn_spelling_extend(out, bytes.length, &spelled);
    return r == LITRYN_OK && bytes.length
               ? litryn_source_copy(source, litryn_source_revision(source), bytes.start,
                                    bytes.length, spelled)
               : r;
}

bool litryn_language_spells(const litryn_source *source, litryn_language_bytes bytes,
                            const char *word)
{
    char piece[64];
    bool same = strlen(word) == bytes.length;
    for (size_t k = 0; same && k < bytes.length; k += sizeof(piece))
    {
        const size_t n = bytes.length - k < sizeof(piece) ? bytes.length - k : sizeof(piece);
        same = litryn_source_copy(source, litryn_source_revision(source), bytes.start + k, n,
                                  piece) == LITRYN_OK &&
               !memcmp(piece, word + k, n);
    }
    return same;
}

bool litryn_language_labelled(const litryn_source *source, litryn_language_bytes word)
{
    const size_t length = litryn_source_length(source);
    unsigned char byte = ' ';
    for (size_t at = word.start + word.length; at < length && (byte == ' ' || byte == '\t'); ++at)
    {
        if (litryn_source_copy(source, litryn_source_revision(source), at, 1, &byte) != LITRYN_OK)
        {
            return false;
        }
    }
    return byte == ':';
}
