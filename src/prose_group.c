#include "prose_group.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* The text of a group read from its first byte to its last. */
typedef struct prose_reader
{
    litryn_vector *edits;
    size_t at;
    /* The line endings since the last byte that is none of them, a space or a tab: how many, where
     * the first of them ends and where the last does. */
    size_t endings, first, last;
    size_t hyphens; /* Those a line starts with so far, SIZE_MAX past its start. */
    bool carriage;  /* The byte before was a carriage return. */
} prose_reader;

static litryn_result edit_put(litryn_vector *edits, size_t start, size_t end, const char *insert,
                              size_t length)
{
    const litryn_source_edit edit = {.start = start,
                                     .delete_length = end - start,
                                     .insert = length ? insert : NULL,
                                     .insert_length = length};
    return litryn_vector_append(edits, &edit, 1);
}

/* A run of line endings, spaces and tabs is over: a blank line among them goes. */
static litryn_result blanks_end(prose_reader *r)
{
    const bool blank = r->endings > 1;
    r->endings = 0;
    return blank ? edit_put(r->edits, r->first, r->last, NULL, 0) : LITRYN_OK;
}

static litryn_result byte_read(prose_reader *r, unsigned char byte)
{
    const size_t at = r->at++;
    const bool ends = byte == '\n' || byte == '\r';
    const bool pair = byte == '\n' && r->carriage;
    r->carriage = byte == '\r';
    if (ends || byte == ' ' || byte == '\t')
    {
        if (r->hyphens == 2)
        {
            TRY(edit_put(r->edits, at - 2, at - 2, "\\", 1));
        }
        r->hyphens = ends || (r->endings && !r->hyphens) ? 0 : SIZE_MAX;
        r->endings += ends && !pair;
        r->first = ends && r->endings == 1 ? at + 1 : r->first;
        r->last = ends ? at + 1 : r->last;
        return LITRYN_OK;
    }
    TRY(blanks_end(r));
    r->hyphens = byte == '-' && r->hyphens < 2 ? r->hyphens + 1 : SIZE_MAX;
    return byte == '\\' || byte == '{' || byte == '}' ? edit_put(r->edits, at, at, "\\", 1)
                                                      : LITRYN_OK;
}

static litryn_result bytes_read(void *user, const unsigned char *bytes, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        TRY(byte_read(user, bytes[i]));
    }
    return LITRYN_OK;
}

/* Where the opener of a group ends, `[`, its level's `=` and `[`; its start for none. */
static litryn_result opener_end(const litryn_source *source, litryn_u64 revision, size_t start,
                                size_t until, size_t *out)
{
    unsigned char byte = 0;
    size_t at = start;
    *out = start;
    TRY(at < until ? litryn_source_copy(source, revision, at++, 1, &byte) : LITRYN_OK);
    if (byte != '[')
    {
        return LITRYN_OK;
    }
    do
    {
        byte = 0;
        TRY(at < until ? litryn_source_copy(source, revision, at++, 1, &byte) : LITRYN_OK);
    } while (byte == '=');
    *out = byte == '[' ? at : start;
    return LITRYN_OK;
}

litryn_result litryn_prose_group_open(const litryn_source *source, litryn_u64 revision,
                                      const litryn_prose_group *group, litryn_vector *edits)
{
    size_t open;
    TRY(opener_end(source, revision, group->start, group->text, &open));
    /* Its closer is as long as its opener. */
    const size_t delimiter = open - group->start;
    if (!delimiter || group->text_end < group->text || group->end < group->text_end ||
        group->end - group->text_end < delimiter)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t from = group->lines ? open : group->text;
    const size_t until = group->lines ? group->end - delimiter : group->text_end;
    prose_reader reader = {.edits = edits, .at = from, .hyphens = SIZE_MAX};
    TRY(edit_put(edits, group->start, from, "{", 1));
    TRY(litryn_source_visit(source, revision, from, until - from, bytes_read, &reader));
    TRY(blanks_end(&reader));
    return edit_put(edits, until, group->end, "}", 1);
}

/* Where the delimiter `bracket`, `=`s and `bracket` that starts at `at` ends: `at` for none. */
static size_t delimiter_end(const unsigned char *bytes, size_t length, size_t at,
                            unsigned char bracket)
{
    size_t end = at + 1;
    while (end < length && bytes[end] == '=')
    {
        ++end;
    }
    return at < length && bytes[at] == bracket && end < length && bytes[end] == bracket ? end + 1
                                                                                        : at;
}

bool litryn_prose_group_half(const void *markup, size_t length)
{
    const unsigned char *const bytes = markup;
    for (size_t at = 0; at < length; ++at)
    {
        const size_t opened = delimiter_end(bytes, length, at, '[');
        if (opened == at)
        {
            if (delimiter_end(bytes, length, at, ']') != at)
            {
                return true;
            }
            continue;
        }
        size_t closer = opened;
        while (closer < length &&
               delimiter_end(bytes, length, closer, ']') != closer + (opened - at))
        {
            ++closer;
        }
        if (closer == length)
        {
            return true;
        }
        at = closer + (opened - at) - 1;
    }
    return false;
}
