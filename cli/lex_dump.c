#include <stdio.h>

#include "litryn/lexer.h"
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

int main(int argc, char **argv)
{
    litryn_vector contents = {0};
    litryn_source *source = NULL;
    litryn_token_stream *stream = NULL;
    litryn_result result;
    int exit_status = 1;
    if (argc != 2)
    {
        fprintf(stderr, "Usage: litryn_lex_dump FILE\n");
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
    result = litryn_token_stream_create(litryn_allocator_system(), &stream);
    if (result != LITRYN_OK)
    {
        goto done;
    }
    result = litryn_token_stream_lex(stream, source, litryn_source_revision(source));
    if (result != LITRYN_OK)
    {
        goto done;
    }
    for (size_t i = 0; i < litryn_token_stream_count(stream); ++i)
    {
        litryn_token token;
        const unsigned char *bytes = contents.data;
        result = litryn_token_stream_get(stream, i, &token);
        if (result != LITRYN_OK)
        {
            goto done;
        }
        printf("%zu..%zu  %s ", token.start, token.start + token.length,
               litryn_token_kind_name(token.kind));
        /* The host already owns these file bytes. Do not perform repeated
         * source seeks just to print each token of a fragmented document. */
        print_bytes(bytes + token.start, token.length);
        putchar('\n');
    }
    if (fflush(stdout) != 0 || ferror(stdout) != 0)
    {
        fprintf(stderr, "Cannot write token dump\n");
        goto done;
    }
    exit_status = 0;

done:
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Token dump failed: %s\n", litryn_result_string(result));
    }
    litryn_token_stream_destroy(stream);
    litryn_source_destroy(source);
    litryn_vector_destroy(&contents);
    return exit_status;
}
