#include <stdio.h>
#include <time.h>

#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "litryn/version.h"

static litryn_result count_span(void *user, const unsigned char *bytes, size_t length)
{
    size_t *count = user;
    (void)bytes;
    (void)length;
    ++*count;
    return LITRYN_OK;
}

static bool run_case(const char *name, size_t length, const unsigned char *pattern,
                     size_t pattern_length, bool fragmented)
{
    const size_t repetitions = 3;
    const size_t stride = 256;
    void *memory = NULL;
    unsigned char *bytes;
    litryn_source *source = NULL;
    litryn_token_stream *stream = NULL;
    litryn_vector edits = {0};
    litryn_syntax_tree *tree = NULL;
    size_t spans = 0;
    litryn_result result;
    clock_t start;
    clock_t finish;
    clock_t traversal_start;
    clock_t traversal_finish;
    size_t checksum = 0;
    length = length / pattern_length * pattern_length;
    result = litryn_allocate(litryn_allocator_system(), length, 1, &memory);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    bytes = memory;
    for (size_t i = 0; i < length; ++i)
    {
        bytes[i] = pattern[i % pattern_length];
    }
    if (fragmented)
    {
        for (size_t i = 0; i < length / stride; ++i)
        {
            bytes[i * stride] ^= 0x80;
        }
    }
    result = litryn_source_create(litryn_allocator_system(), bytes, length, &source);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    if (fragmented)
    {
        /* One batch restores the same logical prose as the flat case while
         * retaining original/add spans. Setup and lexing are outside parse timing. */
        result = litryn_vector_init(&edits, litryn_allocator_system(), sizeof(litryn_source_edit),
                                    _Alignof(litryn_source_edit));
        if (result != LITRYN_OK)
        {
            goto done;
        }
        result = litryn_vector_reserve(&edits, length / stride);
        if (result != LITRYN_OK)
        {
            goto done;
        }
        for (size_t i = 0; i < length / stride; ++i)
        {
            const size_t position = i * stride;
            const litryn_source_edit edit = {position, 1, bytes + position, 1};
            bytes[position] ^= 0x80;
            result = litryn_vector_append(&edits, &edit, 1);
            if (result != LITRYN_OK)
            {
                goto done;
            }
        }
        result = litryn_source_apply(source, 1, edits.data, edits.length);
        if (result != LITRYN_OK)
        {
            goto done;
        }
    }
    result = litryn_token_stream_create(litryn_allocator_system(), &stream);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result =
        litryn_source_visit(source, litryn_source_revision(source), 0, length, count_span, &spans);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_syntax_tree_create(litryn_allocator_system(), &tree);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_token_stream_lex(stream, source, litryn_source_revision(source));
    if (result != LITRYN_OK)
    {
        goto done;
    }
    start = clock();
    for (size_t i = 0; i < repetitions; ++i)
    {
        result = litryn_syntax_tree_parse(tree, source, stream, litryn_source_revision(source));
        if (result != LITRYN_OK)
        {
            goto done;
        }
    }
    finish = clock();
    if (litryn_syntax_tree_diagnostic_count(tree) != 0)
    {
        result = LITRYN_ERROR_INVALID_ARGUMENT;
        goto done;
    }
    traversal_start = clock();
    for (size_t index = 0; index < litryn_syntax_tree_node_count(tree); ++index)
    {
        litryn_syntax_node_info node;
        result = litryn_syntax_tree_node(tree, index, &node);
        if (result != LITRYN_OK)
        {
            goto done;
        }
        checksum ^= node.start + node.length + node.child_count + node.slice_count +
                    (size_t)node.kind + (size_t)node.flags;
    }
    for (size_t index = 0; index < litryn_syntax_tree_ledger_count(tree); ++index)
    {
        litryn_token token;
        result = litryn_syntax_tree_ledger_token(tree, index, &token);
        if (result != LITRYN_OK)
        {
            goto done;
        }
        checksum ^= token.start + token.length + (size_t)token.kind + (size_t)token.punctuation;
    }
    traversal_finish = clock();
    printf("%s: %zu bytes, %zu spans, %zu nodes, %zu full parses", name, length, spans,
           litryn_syntax_tree_node_count(tree), repetitions);
    if (start == (clock_t)-1 || finish == (clock_t)-1 || finish < start)
    {
        printf("; CPU timer unavailable\n");
    }
    else
    {
        const double seconds = ((double)finish - (double)start) / (double)CLOCKS_PER_SEC;
        printf("; %.6f CPU seconds", seconds);
        if (seconds > 0.0)
        {
            printf("; %.2f MiB/s", ((double)length / 1048576.0) * (double)repetitions / seconds);
        }
    }
    if (traversal_start == (clock_t)-1 || traversal_finish == (clock_t)-1 ||
        traversal_finish < traversal_start)
        printf("; traversal CPU timer unavailable");
    else
        printf("; traversal %.6f CPU seconds",
               ((double)traversal_finish - (double)traversal_start) / (double)CLOCKS_PER_SEC);
    printf("; checksum=%zu\n", checksum);

done:
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Parser benchmark failed: %s\n", litryn_result_string(result));
    }
    litryn_syntax_tree_destroy(tree);
    litryn_token_stream_destroy(stream);
    litryn_source_destroy(source);
    litryn_vector_destroy(&edits);
    litryn_deallocate(litryn_allocator_system(), memory, length, 1);
    return result == LITRYN_OK;
}

int main(void)
{
    const size_t mib = (size_t)1024 * 1024;
    const unsigned char structures[] =
        "\\figure(width: 70%, caption: [[Raw Content]], image: \"plot.png\")\n";
    const unsigned char expressions[] =
        "\\x(width: \\lua{return units.min(page.width / 2, units.cm(14))}, visible: \\lua{return n "
        "> 3 and enabled}, x: 2 * 3)\n";
    const unsigned char nested[] =
        "\\x(a: (b: (c: (d: (e: (f: (g: (h: (i: (j: (k: (l: 1,))))))))))))\n";
    const unsigned char formatted[] =
        "Paragraph \\strong{outer \\emph{inner} outer} with `*opaque*`, $ **opaque** $, "
        "plain, and \\ref(x).\n\n";
    printf("Litryn %s structural parser baseline (%s); lexing/setup excluded\n",
           litryn_version_string(), litryn_build_compiler());
    return run_case("1 MiB constructs", mib, structures, sizeof(structures) - 1, false) &&
                   run_case("1 MiB expressions", mib, expressions, sizeof(expressions) - 1,
                            false) &&
                   run_case("1 MiB nested records", mib, nested, sizeof(nested) - 1, false) &&
                   run_case("1 MiB formatted prose", mib, formatted, sizeof(formatted) - 1,
                            false) &&
                   run_case("1 MiB fragmented constructs", mib, structures, sizeof(structures) - 1,
                            true)
               ? 0
               : 1;
}
