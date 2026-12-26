#include "deleted_space.h"
#include <utf8proc.h>

litryn_deleted_beside litryn_deleted_beside_of(litryn_u32 scalar)
{
    switch (scalar)
    {
        case ',':
        case '.':
        case ';':
        case ':':
        case '!':
        case '?':
        case 0x2026: /* An ellipsis. */
            return LITRYN_DELETED_BESIDE_CLOSING;
        case '\'':
        case '"':
            return LITRYN_DELETED_BESIDE_QUOTE;
        default:
            break;
    }
    switch (utf8proc_category((utf8proc_int32_t)scalar))
    {
        case UTF8PROC_CATEGORY_PS:
            return LITRYN_DELETED_BESIDE_OPENING;
        case UTF8PROC_CATEGORY_PE:
            return LITRYN_DELETED_BESIDE_CLOSING;
        /* The categories name the English sides: »…« and „…“ close with an "initial" mark, ”…”
         * opens with a "final" one. */
        case UTF8PROC_CATEGORY_PI:
        case UTF8PROC_CATEGORY_PF:
            return LITRYN_DELETED_BESIDE_QUOTE;
        default:
            return LITRYN_DELETED_BESIDE_WORD;
    }
}

static bool space(litryn_deleted_beside b)
{
    return b == LITRYN_DELETED_BESIDE_SPACE || b == LITRYN_DELETED_BESIDE_LINE;
}

litryn_deleted_beside litryn_deleted_quote(litryn_deleted_beside beyond, bool after)
{
    const litryn_deleted_beside mark =
        after ? LITRYN_DELETED_BESIDE_CLOSING : LITRYN_DELETED_BESIDE_OPENING;
    return space(beyond) || beyond == LITRYN_DELETED_BESIDE_EDGE || beyond == mark
               ? mark
               : LITRYN_DELETED_BESIDE_WORD;
}

litryn_deleted_space litryn_deleted_space_of(litryn_deleted_beside before,
                                             litryn_deleted_beside after)
{
    if (space(before) && space(after))
    {
        /* The page shows the same whichever goes: the source keeps its line ending. */
        return after == LITRYN_DELETED_BESIDE_LINE && before == LITRYN_DELETED_BESIDE_SPACE
                   ? LITRYN_DELETED_SPACE_BEFORE
                   : LITRYN_DELETED_SPACE_AFTER;
    }
    if (space(before))
    {
        return after == LITRYN_DELETED_BESIDE_EDGE || after == LITRYN_DELETED_BESIDE_CLOSING
                   ? LITRYN_DELETED_SPACE_BEFORE
                   : LITRYN_DELETED_SPACE_NONE;
    }
    return space(after) &&
                   (before == LITRYN_DELETED_BESIDE_EDGE || before == LITRYN_DELETED_BESIDE_OPENING)
               ? LITRYN_DELETED_SPACE_AFTER
               : LITRYN_DELETED_SPACE_NONE;
}
