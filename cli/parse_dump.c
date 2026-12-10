#include <stdio.h>

#include "litryn/syntax.h"
#include "litryn/vector.h"

static bool read_file(const char *path, litryn_vector *contents)
{
    unsigned char buffer[4096];
    FILE *file = fopen(path, "rb");
    bool success = true;
    if (file == NULL)
    {
        fprintf(stderr, "Cannot open input: %s\n", path);
        return false;
    }
    for (;;)
    {
        const size_t count = fread(buffer, 1, sizeof(buffer), file);
        const litryn_result result = litryn_vector_append(contents, buffer, count);
        if (result != LITRYN_OK)
        {
            fprintf(stderr, "Cannot retain input: %s\n", litryn_result_string(result));
            success = false;
            break;
        }
        if (count < sizeof(buffer))
        {
            if (ferror(file) != 0)
            {
                fprintf(stderr, "Cannot read input: %s\n", path);
                success = false;
            }
            break;
        }
    }
    if (fclose(file) != 0)
    {
        fprintf(stderr, "Cannot close input: %s\n", path);
        success = false;
    }
    return success;
}

static void print_bytes(const unsigned char *bytes, size_t length)
{
    putchar('"');
    for (size_t i = 0; i < length; ++i)
    {
        switch (bytes[i])
        {
            case '\n':
                fputs("\\n", stdout);
                break;
            case '\r':
                fputs("\\r", stdout);
                break;
            case '\t':
                fputs("\\t", stdout);
                break;
            case '\\':
                fputs("\\\\", stdout);
                break;
            case '"':
                fputs("\\\"", stdout);
                break;
            default:
                if (bytes[i] >= 0x20 && bytes[i] <= 0x7e)
                {
                    putchar((int)bytes[i]);
                }
                else
                {
                    printf("\\x%02x", (unsigned int)bytes[i]);
                }
                break;
        }
    }
    putchar('"');
}

typedef struct continuation
{
    size_t node;
    size_t depth;
} continuation;

static litryn_result dump(const litryn_syntax_tree *tree, const litryn_source *source)
{
    litryn_vector stack = {0};
    size_t id = litryn_syntax_tree_root(tree);
    size_t depth = 0;
    litryn_result result = litryn_vector_init(&stack, litryn_allocator_system(),
                                              sizeof(continuation), _Alignof(continuation));
    if (result != LITRYN_OK)
    {
        return result;
    }
    while (id != LITRYN_SYNTAX_NONE)
    {
        litryn_syntax_node_info info;
        size_t child;
        size_t sibling;
        unsigned char bytes[64];
        size_t length;
        result = litryn_syntax_tree_node(tree, id, &info);
        if (result != LITRYN_OK)
        {
            break;
        }
        for (size_t i = 0; i < depth; ++i)
        {
            fputs("  ", stdout);
        }
        printf("%s %zu..%zu", litryn_syntax_kind_name(info.kind), info.start,
               info.start + info.length);
        if ((info.flags & LITRYN_SYNTAX_FLAG_MISSING) != 0)
        {
            fputs(" [missing]", stdout);
        }
        if ((info.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0)
        {
            fputs(" [error]", stdout);
        }
        if (info.slice_count != 0)
        {
            length = info.length < sizeof(bytes) ? info.length : sizeof(bytes);
            result = litryn_source_copy(source, litryn_syntax_tree_source_revision(tree),
                                        info.start, length, bytes);
            if (result != LITRYN_OK)
            {
                break;
            }
            putchar(' ');
            print_bytes(bytes, length);
            if (length != info.length)
            {
                fputs("...", stdout);
            }
            printf(" (%zu slices)", info.slice_count);
        }
        putchar('\n');
        result = litryn_syntax_tree_first_child(tree, id, &child);
        if (result != LITRYN_OK)
        {
            break;
        }
        result = litryn_syntax_tree_next_sibling(tree, id, &sibling);
        if (result != LITRYN_OK)
        {
            break;
        }
        if (child != LITRYN_SYNTAX_NONE)
        {
            if (sibling != LITRYN_SYNTAX_NONE)
            {
                const continuation next = {
                    .node = sibling,
                    .depth = depth,
                };
                result = litryn_vector_append(&stack, &next, 1);
                if (result != LITRYN_OK)
                {
                    break;
                }
            }
            ++depth;
            id = child;
        }
        else if (sibling != LITRYN_SYNTAX_NONE)
        {
            id = sibling;
        }
        else if (stack.length != 0)
        {
            const continuation next = ((const continuation *)stack.data)[--stack.length];
            id = next.node;
            depth = next.depth;
        }
        else
        {
            id = LITRYN_SYNTAX_NONE;
        }
    }
    litryn_vector_destroy(&stack);
    for (size_t i = 0; result == LITRYN_OK && i < litryn_syntax_tree_diagnostic_count(tree); ++i)
    {
        litryn_syntax_diagnostic diagnostic;
        result = litryn_syntax_tree_diagnostic(tree, i, &diagnostic);
        if (result == LITRYN_OK)
        {
            printf("diagnostic %s %zu..%zu node=%zu\n",
                   litryn_syntax_diagnostic_name(diagnostic.code), diagnostic.start,
                   diagnostic.start + diagnostic.length, diagnostic.node);
        }
    }
    return result;
}

int main(int argc, char **argv)
{
    litryn_vector contents = {0};
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *tree = NULL;
    litryn_result result;
    int status = 1;
    if (argc != 2)
    {
        fprintf(stderr, "Usage: litryn_parse_dump FILE\n");
        return 1;
    }
    result = litryn_vector_init(&contents, litryn_allocator_system(), 1, 1);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    if (!read_file(argv[1], &contents))
    {
        goto done;
    }
    result =
        litryn_source_create(litryn_allocator_system(), contents.data, contents.length, &source);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_token_stream_create(litryn_allocator_system(), &tokens);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_syntax_tree_create(litryn_allocator_system(), &tree);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_token_stream_lex(tokens, source, 1);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_syntax_tree_parse(tree, source, tokens, 1);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = dump(tree, source);
    if (result == LITRYN_OK && ferror(stdout) == 0 && fflush(stdout) == 0)
    {
        status = 0;
    }
done:
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Syntax dump: %s\n", litryn_result_string(result));
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_vector_destroy(&contents);
    return status;
}
