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

bool litryn_editor_typed_unit(litryn_u64 *word, unsigned *unit)
{
    const litryn_u64 high = *word >> 8;
    *unit = (unsigned)high;
    *word &= 0xffu;
    return high < LITRYN_PUBLISHING_UNIT_COUNT;
}

litryn_result litryn_editor_read_property(const unsigned char *words, const void *text,
                                          size_t length, litryn_publishing_property_change *out)
{
    const litryn_u64 field = decode(words, 8);
    const litryn_u64 inherit = decode(words + 8, 8);
    litryn_u64 boolean = decode(words + 16, 8);
    const litryn_u64 numerator = decode(words + 24, 8);
    const litryn_u64 denominator = decode(words + 32, 8);
    /* A size's unit as typed. */
    unsigned unit = 0;
    const bool united =
        field != LITRYN_PRESENTATION_SIZE || inherit || litryn_editor_typed_unit(&boolean, &unit);
    /* An OpenType property's value, `tracking` and `math-font` travel as their spelling, `small`,
     * `false`, `[1, 3]`, `0.05em`, a family name. */
    const bool textual =
        field == LITRYN_PRESENTATION_FAMILY || field == LITRYN_PRESENTATION_LANGUAGE ||
        (field >= LITRYN_PRESENTATION_CAPS && field < LITRYN_PRESENTATION_PROPERTY_COUNT);
    const bool flag =
        field == LITRYN_PRESENTATION_STRONG || field == LITRYN_PRESENTATION_EMPHASIS ||
        field == LITRYN_PRESENTATION_UNDERLINE || field == LITRYN_PRESENTATION_OVERLINE;
    /* A color travels as 0xRRGGBB over one, or as a paint's spelling, a colour's or a gradient's
     * name, with zero over one; a weight as a Boolean (700 or 400) or as its number's spelling,
     * italic as a Boolean or `toggle` (LANGUAGE §6), an underline or an overline as a Boolean or as
     * its line's spelling, `(skip: false)` (LANGUAGE §5). */
    const bool painted =
        (field == LITRYN_PRESENTATION_COLOR || flag) && !inherit && length && !boolean;
    const bool color = field == LITRYN_PRESENTATION_COLOR && !inherit && !length;
    if (!united || field >= LITRYN_PRESENTATION_PROPERTY_COUNT || inherit > 1 || boolean > 1 ||
        (color && (numerator > 0xffffffu || denominator != 1)) ||
        (!color && (inherit || field != LITRYN_PRESENTATION_SIZE) &&
         (numerator || denominator != 1)) ||
        ((inherit || !flag) && boolean) || ((inherit || !textual) && length && !painted) ||
        (!inherit && textual && !length) || !denominator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_publishing_property_change){
        .field = (litryn_presentation_property)field,
        .inherit = inherit != 0,
        .boolean = boolean != 0,
        .size = {.absolute = {numerator, denominator, false}, .em = {0, 1, false}},
        .text = text,
        .length = length,
        .unit = unit};
    return LITRYN_OK;
}

litryn_result litryn_editor_read_typing(const unsigned char **at, const unsigned char *end,
                                        size_t count, litryn_vector *out, litryn_editor_command *c)
{
    enum
    {
        RECORD = 56
    };

    litryn_vector_clear(out);
    for (size_t i = 0; i < count; ++i)
    {
        const unsigned char *const words = *at;
        const litryn_u64 kind = end - words >= RECORD ? decode(words, 8) : UINT64_MAX;
        const litryn_u64 length = end - words >= RECORD ? decode(words + 48, 8) : 0;
        if (kind > LITRYN_EDITOR_TYPING_KEPT || length > (size_t)(end - words) - RECORD)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_editor_typing_format format = {.kind = (litryn_editor_typing_kind)kind};
        const unsigned char *const text = words + RECORD;
        litryn_result r = LITRYN_OK;
        if (kind == LITRYN_EDITOR_TYPING_PROPERTY)
        {
            r = litryn_editor_read_property(words + 8, text, (size_t)length, &format.property);
        }
        else
        {
            /* A mark is its wrapper and whether it is put on, what an edit left the revision it
             * made; the others are their text. */
            const bool mark = kind == LITRYN_EDITOR_TYPING_MARK;
            const bool kept = kind == LITRYN_EDITOR_TYPING_KEPT;
            const litryn_u64 first = decode(words + 8, 8);
            const litryn_u64 on = decode(words + 16, 8);
            for (size_t k = 24; k < 48; ++k)
            {
                r = words[k] ? LITRYN_ERROR_INVALID_ARGUMENT : r;
            }
            r = (kept ? !first
                      : first > (mark ? (litryn_u64)LITRYN_AUTHORED_WRAPPER_UNDERLINE : 0)) ||
                        on > mark || (mark || kept) == (length != 0)
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : r;
            format.wrapper = mark ? (litryn_authored_wrapper_kind)first : format.wrapper;
            format.revision = kept ? first : 0;
            format.on = on != 0;
            format.text = text;
            format.length = (size_t)length;
        }
        r = r == LITRYN_OK ? litryn_vector_append(out, &format, 1) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
        *at = text + length;
    }
    c->formats = out->data;
    c->format_count = count;
    return LITRYN_OK;
}

litryn_result litryn_editor_read_visual(const unsigned char *payload, size_t length,
                                        litryn_vector *typing, litryn_vector *cuts,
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
    /* The action; above it how many formats, chosen at the caret for the text, stand before it;
     * bit 16: a deletion taking what the last key selected. Bits 24 to 31 offer additional inputs.
     */
    const litryn_u64 action = v[10] & 0xFF;
    const size_t formats = (size_t)((v[10] >> 8) & 0xFF);
    const litryn_u64 taking = (v[10] >> 16) & 0xFF;
    const litryn_u64 repeats = v[10] >> 24;
    /* Action 4, a paste carrying source: the length of its text, the text, then the source. */
    const bool paste = action == 4;
    const unsigned char *at = payload + 88;
    const unsigned char *const end = payload + length;
    if (v[7] > SIZE_MAX || v[8] > SIZE_MAX || v[9] > SIZE_MAX || action > 4 ||
        (formats && action && !paste) || taking > 1 || repeats > LITRYN_LIVE_MAX_REPEATS ||
        (paste && taking) || (repeats && formats) ||
        (taking && (formats || action == 1 || (!action && length > 88))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result r = litryn_editor_read_typing(&at, end, formats, typing, c);
    const size_t rest = r == LITRYN_OK ? (size_t)(end - at) : 0;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* A text offer names its Undo boundaries as ends in the text, and also
     * in the source when every input carries source. */
    const size_t inputs = !action || paste ? (size_t)repeats : 0;
    const size_t width = paste ? 16u : 8u;
    if (inputs * width > rest)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t body = rest - inputs * width;
    if (inputs)
    {
        litryn_result read =
            litryn_vector_init(cuts, typing->allocator, sizeof(litryn_live_input_end),
                               _Alignof(litryn_live_input_end));
        for (size_t i = 0; read == LITRYN_OK && i < inputs; ++i)
        {
            const litryn_u64 offset = decode(at, 8);
            const litryn_u64 source = paste ? decode(at + 8, 8) : 0;
            const litryn_live_input_end cut = {(size_t)offset, (size_t)source};
            read = offset > SIZE_MAX || source > SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT
                                                          : litryn_vector_append(cuts, &cut, 1);
            at += width;
        }
        if (read != LITRYN_OK)
        {
            return read;
        }
        c->cuts = cuts->data;
    }
    const litryn_u64 text = paste && body > 8 ? decode(at, 8) : 0;
    if (paste && (body <= 8 || text >= body - 8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    c->target = (litryn_live_edit_target){v[0], v[1], v[2],         v[3],         v[4],
                                          v[5], v[6], (size_t)v[7], (size_t)v[8], (size_t)v[9]};
    c->action = paste ? LITRYN_LIVE_EDIT_REPLACE_RANGE : (litryn_live_edit_action)action;
    c->taking = taking != 0;
    c->repeats = (unsigned)repeats;
    c->text = at + (paste ? 8 : 0);
    c->length = paste ? (size_t)text : body;
    c->source = paste ? at + 8 + c->length : NULL;
    c->source_length = paste ? body - 8 - c->length : 0;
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
