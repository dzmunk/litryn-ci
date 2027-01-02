#include "parser_cursor.h"
#include "command_names.h"
#include "eight_bytes.h"

#include <assert.h>

static void read_span(litryn_parser_cursor *cursor)
{
    if (!litryn_source_cursor_span(&cursor->source, &cursor->bytes, &cursor->available))
    {
        assert(cursor->position == litryn_source_length(cursor->source.source));
        cursor->bytes = NULL;
        cursor->available = 0;
    }
}

litryn_result litryn_parser_cursor_init(const litryn_source *source, litryn_u64 revision,
                                        litryn_parser_cursor *out_cursor)
{
    litryn_parser_cursor cursor = {0};
    litryn_result result;
    if (source == NULL || out_cursor == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    cursor.length = litryn_source_length(source);
    cursor.line_prefix = true;
    result = litryn_source_cursor_seek(source, 0, &cursor.source);
    if (result != LITRYN_OK)
    {
        return result;
    }
    read_span(&cursor);
    *out_cursor = cursor;
    return LITRYN_OK;
}

litryn_result litryn_parser_cursor_seek(litryn_parser_cursor *cursor, size_t position)
{
    litryn_source_cursor source;
    litryn_result result;
    if (cursor == NULL || position > cursor->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_source_cursor_seek(cursor->source.source, position, &source);
    if (result != LITRYN_OK)
    {
        return result;
    }
    cursor->source = source;
    cursor->position = position;
    read_span(cursor);
    /* Comment admission depends on the bytes since the last line ending. Only
     * preceding horizontal whitespace is inspected; the source BOM preamble
     * counts as a line start. */
    cursor->line_prefix = true;
    for (size_t at = position; at != 0; --at)
    {
        unsigned char byte = 0;
        result = litryn_source_copy(
            cursor->source.source, litryn_source_revision(cursor->source.source), at - 1, 1, &byte);
        if (result != LITRYN_OK)
        {
            return result;
        }
        if (byte != ' ' && byte != '\t')
        {
            unsigned char bom[3] = {0};
            cursor->line_prefix = byte == '\n' || byte == '\r' ||
                                  (at == 3 &&
                                   litryn_source_copy(cursor->source.source,
                                                      litryn_source_revision(cursor->source.source),
                                                      0, 3, bom) == LITRYN_OK &&
                                   bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf);
            break;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_parser_cursor_line(litryn_parser_cursor *cursor)
{
    const size_t position = cursor->position;
    size_t start = position;
    for (bool found = false; !found && start != 0;)
    {
        unsigned char bytes[256];
        size_t left = start < sizeof(bytes) ? start : sizeof(bytes);
        const litryn_result result =
            litryn_source_copy(cursor->source.source, litryn_source_revision(cursor->source.source),
                               start - left, left, bytes);
        if (result != LITRYN_OK)
        {
            return result;
        }
        while (left != 0 && bytes[left - 1] != '\n' && bytes[left - 1] != '\r')
        {
            --left;
            --start;
        }
        found = left != 0;
    }
    const litryn_result result = litryn_parser_cursor_seek(cursor, start);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (start == 0 && litryn_parser_matches(*cursor, "\xef\xbb\xbf"))
    {
        start = 3;
        litryn_parser_advance(cursor, start);
    }
    cursor->line_start = start;
    cursor->indentation = 0;
    cursor->line_prefix = true;
    litryn_parser_advance(cursor, position - start);
    return LITRYN_OK;
}

int litryn_parser_peek(const litryn_parser_cursor *cursor, size_t ahead)
{
    litryn_source_cursor source;
    const unsigned char *bytes;
    size_t available;
    if (cursor == NULL || ahead >= cursor->length - cursor->position)
    {
        return -1;
    }
    /* Most lookahead is within the current span: read it there, the cursor (a tree path) not
     * copied. */
    if (ahead < cursor->available)
    {
        return cursor->bytes[ahead];
    }
    source = cursor->source;
    litryn_source_cursor_advance(&source, ahead);
    if (!litryn_source_cursor_span(&source, &bytes, &available) || available == 0)
    {
        return -1;
    }
    return bytes[0];
}

void litryn_parser_advance(litryn_parser_cursor *cursor, size_t length)
{
    assert(length <= cursor->length - cursor->position);
    while (length != 0 && cursor->bytes)
    {
        assert(cursor->available);
        const size_t take = length < cursor->available ? length : cursor->available;
        for (size_t i = 0; i < take; ++i)
        {
            const unsigned char byte = cursor->bytes[i];
            ++cursor->position;
            if (byte == '\r' || byte == '\n')
            {
                cursor->line_start = cursor->position;
                cursor->indentation = 0;
                cursor->line_prefix = true;
            }
            else if (cursor->line_prefix && (byte == ' ' || byte == '\t'))
            {
                ++cursor->indentation;
            }
            else
            {
                cursor->line_prefix = false;
            }
            cursor->previous = byte;
        }
        litryn_source_cursor_advance(&cursor->source, take);
        cursor->bytes += take;
        cursor->available -= take;
        if (!cursor->available)
        {
            read_span(cursor);
        }
        length -= take;
    }
    assert(!length);
}

/* Whether one of eight bytes may begin more than text (litryn_parser_text): a character from `[` to
 * `_` or from `{` to the end of ASCII, by its low five bits, a hyphen or one below a space. */
static bool other_among(uint64_t eight)
{
    const uint64_t late = (eight & LITRYN_EIGHT(0x1fu)) + LITRYN_EIGHT(5u);
    return (late & eight >> 1 & ~eight >> 2 & LITRYN_EIGHT(0x20u)) ||
           litryn_eight_below(eight, ' ') || litryn_eight_are(eight, '-');
}

void litryn_parser_text(litryn_parser_cursor *cursor)
{
    static const bool other[256] = {['\n'] = true, ['\r'] = true, ['\\'] = true, ['{'] = true,
                                    ['}'] = true,  [']'] = true,  ['^'] = true,  ['_'] = true,
                                    ['|'] = true,  ['-'] = true};
    while (cursor->available && cursor->position < cursor->length && !other[cursor->bytes[0]])
    {
        if (cursor->line_prefix)
        {
            litryn_parser_advance(cursor, 1); /* It may indent the line. */
            continue;
        }
        const size_t left = cursor->length - cursor->position;
        const size_t most = cursor->available < left ? cursor->available : left;
        size_t length = 1;
        for (size_t near = 1; length == near && length < most;)
        {
            while (most - length >= 8 && !other_among(litryn_eight_bytes(cursor->bytes + length)))
            {
                length += 8;
            }
            near = most - length < 8 ? most : length + 8;
            while (length < near && !other[cursor->bytes[length]])
            {
                ++length;
            }
        }
        cursor->previous = cursor->bytes[length - 1];
        cursor->position += length;
        litryn_source_cursor_advance(&cursor->source, length);
        cursor->bytes += length;
        cursor->available -= length;
        if (!cursor->available)
        {
            read_span(cursor);
        }
    }
}

bool litryn_parser_matches(litryn_parser_cursor cursor, const char *ascii)
{
    while (*ascii != '\0')
    {
        if (litryn_parser_peek(&cursor, 0) != (unsigned char)*ascii)
        {
            return false;
        }
        litryn_parser_advance(&cursor, 1);
        ++ascii;
    }
    return true;
}

size_t litryn_parser_newline(const litryn_parser_cursor *cursor)
{
    const int byte = litryn_parser_peek(cursor, 0);
    if (byte == '\r')
    {
        return litryn_parser_peek(cursor, 1) == '\n' ? 2u : 1u;
    }
    return byte == '\n' ? 1u : 0u;
}

bool litryn_parser_name_continues(int byte, int following)
{
    return litryn_name_continues(byte, following);
}

static int header_peek(void *state, size_t ahead)
{
    return litryn_parser_peek(state, ahead);
}

static void header_advance(void *state, size_t length)
{
    litryn_parser_advance(state, length);
}

bool litryn_parser_comment_opens(litryn_parser_cursor cursor)
{
    if (!litryn_parser_matches(cursor, "--"))
    {
        return false;
    }
    if (cursor.code)
    {
        return true;
    }
    if (!cursor.line_prefix)
    {
        return false;
    }
    return litryn_parser_comment_before(litryn_parser_peek(&cursor, 2));
}

bool litryn_parser_comment_before(int byte)
{
    return byte < 0 || byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

void litryn_parser_comment_stream(void *state, int (*peek)(void *, size_t),
                                  void (*advance)(void *, size_t))
{
    advance(state, 2);
    int byte;
    while ((byte = peek(state, 0)) >= 0 && byte != '\r' && byte != '\n')
    {
        advance(state, 1);
    }
}

void litryn_parser_comment(litryn_parser_cursor *cursor)
{
    const size_t bound = cursor->length;
    const size_t full = litryn_source_length(cursor->source.source);
    cursor->length = full;
    litryn_parser_comment_stream(cursor, header_peek, header_advance);
    if (bound < full)
    {
        /* A comment ends with its line, which may run past a bounded cursor's end. */
        cursor->length = cursor->position <= bound ? bound : cursor->position;
    }
}
