#include "editor_request.h"

/* `count` changes, then optionally the Source pane's two places (litryn_editor_command.places). */
litryn_result litryn_editor_read_source_changes(litryn_allocator allocator,
                                                const unsigned char *data, size_t length,
                                                size_t count, litryn_vector *out,
                                                litryn_editor_command *command)
{
    litryn_vector changes = {0};
    litryn_result r = litryn_vector_init(&changes, allocator, sizeof(litryn_editor_source_change),
                                         _Alignof(litryn_editor_source_change));
    /* Each change takes at least 24 bytes, so the payload bounds the count (DEVELOPMENT "No
     * artificial limits"). */
    if (r == LITRYN_OK && count > length / 24)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&changes, count);
    }
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (length - at < 24)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_u64 from = decode(data + at, 8);
        const litryn_u64 to = decode(data + at + 8, 8);
        const litryn_u64 size = decode(data + at + 16, 8);
        at += 24;
        if (from > SIZE_MAX || to > SIZE_MAX || size > length - at)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_editor_source_change c = {(size_t)from, (size_t)to, data + at, (size_t)size};
        r = litryn_vector_append(&changes, &c, 1);
        at += (size_t)size;
    }
    if (r == LITRYN_OK && length - at == 32)
    {
        command->source_places = true;
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i, at += 8)
        {
            const litryn_u64 place = decode(data + at, 8);
            command->places[i / 2][i % 2] = (size_t)place;
            r = place > SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        }
    }
    if (r == LITRYN_OK && at != length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&changes);
        return r;
    }
    *out = changes;
    return LITRYN_OK;
}

litryn_result litryn_editor_read_visual(const unsigned char *payload, size_t length,
                                        litryn_editor_command *c)
{
    if (length < 88)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 v[11];
    for (size_t i = 0; i < 11; ++i)
    {
        v[i] = decode(payload + i * 8, 8);
    }
    /* The action, the formats toggled at a caret above it for typed text, and bit 16: a deletion
     * taking what the last key selected. Bits 24 to 27 offer additional keys. */
    const litryn_u64 action = v[10] & 0xFF;
    const litryn_u64 formats = (v[10] >> 8) & 0xFF;
    const litryn_u64 taking = (v[10] >> 16) & 0xFF;
    const litryn_u64 repeats = v[10] >> 24;
    /* Action 4, a paste carrying source: the length of its text, the text, then the source. */
    const bool paste = v[10] == 4;
    const litryn_u64 text = paste && length >= 96 ? decode(payload + 88, 8) : 0;
    if (v[7] > SIZE_MAX || v[8] > SIZE_MAX || v[9] > SIZE_MAX || (action > 3 && !paste) ||
        (paste && (length <= 96 || text >= length - 96)) ||
        formats >= 2u << LITRYN_AUTHORED_WRAPPER_UNDERLINE || (formats && action) || taking > 1 ||
        repeats > LITRYN_LIVE_MAX_REPEATS ||
        (taking && (formats || action == 1 || (!action && length > 88))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    c->target = (litryn_live_edit_target){v[0], v[1], v[2],         v[3],         v[4],
                                          v[5], v[6], (size_t)v[7], (size_t)v[8], (size_t)v[9]};
    c->action = paste ? LITRYN_LIVE_EDIT_REPLACE_RANGE : (litryn_live_edit_action)action;
    c->formats = (unsigned)formats;
    c->taking = taking != 0;
    c->repeats = (unsigned)repeats;
    c->text = payload + (paste ? 96 : 88);
    c->length = paste ? (size_t)text : length - 88;
    c->source = paste ? payload + 96 + c->length : NULL;
    c->source_length = paste ? length - 96 - c->length : 0;
    return LITRYN_OK;
}

litryn_result litryn_editor_read_format(const unsigned char *payload, size_t length,
                                        litryn_editor_command *c)
{
    if (length != 120)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 v[15];
    for (size_t i = 0; i < 15; ++i)
    {
        v[i] = decode(payload + i * 8, 8);
    }
    if (v[0] > 1 || v[1] > LITRYN_AUTHORED_WRAPPER_UNDERLINE || v[2] > 1 || v[3] > SIZE_MAX ||
        v[4] > SIZE_MAX || v[12] > SIZE_MAX || v[13] > SIZE_MAX || v[14] > SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    c->format_visual = v[0] != 0;
    c->wrapper = (litryn_authored_wrapper_kind)v[1];
    c->wrapper_state = (litryn_authored_edit_wrapper_state)v[2];
    c->from = (size_t)v[3];
    c->to = (size_t)v[4];
    c->target = (litryn_live_edit_target){
        v[5], v[6], v[7], v[8], v[9], v[10], v[11], (size_t)v[12], (size_t)v[13], (size_t)v[14]};
    return LITRYN_OK;
}
