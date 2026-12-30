#include "listing_indent.h"

#include "source_cursor.h"

litryn_result litryn_listing_indent(const litryn_source *source, size_t start, size_t length,
                                    size_t *first, size_t *shared)
{
    litryn_source_cursor cursor;
    litryn_source_cursor reference = {0};
    litryn_result r = litryn_source_cursor_seek(source, start, &cursor);
    size_t common = SIZE_MAX; /* Until a line holds something besides indentation. */
    size_t line = start;
    size_t lead = 0;
    size_t matched = 0;
    bool blank = true;
    size_t position = start;
    *first = start;
    for (size_t remaining = length; r == LITRYN_OK && remaining != 0;)
    {
        const unsigned char *bytes;
        size_t count;
        if (!litryn_source_cursor_span(&cursor, &bytes, &count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        count = count > remaining ? remaining : count;
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i, ++position)
        {
            if (bytes[i] == '\n' || bytes[i] == '\r')
            {
                line = position + 1;
                lead = matched = 0;
                blank = true;
            }
            else if (blank && (bytes[i] == ' ' || bytes[i] == '\t'))
            {
                if (common != SIZE_MAX && matched == lead && lead < common)
                {
                    const unsigned char *at = NULL;
                    size_t available = 0;
                    r = lead ? r : litryn_source_cursor_seek(source, *first, &reference);
                    if (r == LITRYN_OK && !litryn_source_cursor_span(&reference, &at, &available))
                    {
                        r = LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    if (r == LITRYN_OK && at[0] == bytes[i])
                    {
                        ++matched;
                        litryn_source_cursor_advance(&reference, 1);
                    }
                }
                ++lead;
            }
            else if (blank)
            {
                blank = false;
                *first = common == SIZE_MAX ? line : *first;
                common = common == SIZE_MAX ? lead : matched < common ? matched : common;
            }
        }
        litryn_source_cursor_advance(&cursor, count);
        remaining -= count;
    }
    *shared = common == SIZE_MAX ? 0 : common;
    return r;
}
