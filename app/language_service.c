#include "language_service.h"
#include <string.h>

litryn_language_answer litryn_language_method(const char *method)
{
    static const struct
    {
        const char *name;
        litryn_language_answer answer;
    } methods[] = {{"textDocument/codeAction", litryn_language_fixes},
                   {"textDocument/completion", litryn_language_complete},
                   {"textDocument/definition", litryn_language_define},
                   {"textDocument/documentSymbol", litryn_language_symbols},
                   {"textDocument/hover", litryn_language_hover},
                   {"textDocument/signatureHelp", litryn_language_call_help},
                   {"textDocument/foldingRange", litryn_language_folds}};

    for (size_t i = 0; i < sizeof(methods) / sizeof(*methods); ++i)
    {
        if (!strcmp(methods[i].name, method))
        {
            return methods[i].answer;
        }
    }
    return NULL;
}

/* Where the client has byte `byte`. */
static litryn_result place_of(const litryn_language_view *view, size_t byte, litryn_line_place *out)
{
    *out = (litryn_line_place){0};
    return view->lines ? litryn_line_index_place(view->lines, view->source, view->unit, byte, out)
                       : litryn_source_projection_to_utf16(view->projection,
                                                           litryn_source_revision(view->source),
                                                           byte, &out->character);
}

litryn_result litryn_language_put_range(const litryn_language_view *view, litryn_json_writer *w,
                                        size_t start, size_t end)
{
    litryn_line_place from;
    litryn_line_place to;
    litryn_result r = place_of(view, start, &from);
    r = r == LITRYN_OK ? place_of(view, end, &to) : r;
    return r == LITRYN_OK ? litryn_json_put(w,
                                            "{\"start\":{\"line\":%zu,\"character\":%zu},"
                                            "\"end\":{\"line\":%zu,\"character\":%zu}}",
                                            from.line, from.character, to.line, to.character)
                          : r;
}

bool litryn_language_read_place(const litryn_json *json, size_t value, litryn_line_place *out)
{
    return litryn_json_whole(json, litryn_json_member(json, value, "line"), &out->line) &&
           litryn_json_whole(json, litryn_json_member(json, value, "character"), &out->character);
}

litryn_result litryn_language_position(const litryn_language_view *view, const litryn_json *json,
                                       size_t value, size_t *at)
{
    litryn_line_place place;
    if (!litryn_language_read_place(json, value, &place) || (!view->lines && place.line))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return view->lines ? litryn_line_index_byte(view->lines, view->source, view->unit, place, at)
                       : litryn_source_projection_to_byte(view->projection,
                                                          litryn_source_revision(view->source),
                                                          place.character, at);
}
