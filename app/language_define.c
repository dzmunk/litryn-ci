#include "language_find.h"

static litryn_result put_range(const litryn_language_view *view, litryn_json_writer *w,
                               litryn_language_bytes bytes)
{
    return litryn_language_put_range(view, w, bytes.start, bytes.start + bytes.length);
}

/* One place, and what the client is told of it: with `word`, what is there and what it is. */
static litryn_result put_declaration(const litryn_language_view *asked, litryn_json_writer *w,
                                     const litryn_language_declaration *d,
                                     litryn_language_bytes word)
{
    litryn_language_other to;
    const bool linked = asked->client.linked;
    litryn_result r = litryn_language_other_init(&to, asked, &d->text);
    (void)litryn_json_put(w, linked ? "{\"targetUri\":" : "{\"uri\":");
    (void)litryn_json_quoted(w, d->text.uri);
    if (r == LITRYN_OK && linked)
    {
        (void)litryn_json_put(w, ",\"originSelectionRange\":");
        r = put_range(asked, w, word);
        (void)litryn_json_put(w, ",\"targetRange\":");
        r = r == LITRYN_OK ? put_range(&to.view, w, d->whole) : r;
    }
    (void)litryn_json_put(w, linked ? ",\"targetSelectionRange\":" : ",\"range\":");
    r = r == LITRYN_OK ? put_range(&to.view, w, d->name) : r;
    (void)litryn_json_put(w, "}");
    litryn_language_other_destroy(&to);
    return r;
}

litryn_result litryn_language_define(const litryn_language_view *asked, const litryn_json *json,
                                     size_t params, litryn_json_writer *w)
{
    litryn_language_caret c;
    litryn_language_bytes part;
    litryn_vector places = {0};
    litryn_result r = litryn_language_caret_read(asked, json, params, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = litryn_vector_init(&places, asked->allocator, sizeof(litryn_language_declaration),
                           _Alignof(litryn_language_declaration));
    r = r == LITRYN_OK ? litryn_language_find(&c, &part, &places) : r;
    const litryn_language_declaration *found = places.data;
    (void)litryn_json_put(w, places.length ? "[" : "null");
    for (size_t i = 0; r == LITRYN_OK && i < places.length; ++i)
    {
        (void)litryn_json_put(w, i ? "," : "");
        r = put_declaration(asked, w, found + i, part);
    }
    (void)litryn_json_put(w, places.length ? "]" : "");
    litryn_vector_destroy(&places);
    litryn_language_caret_release(&c);
    return r == LITRYN_OK ? w->status : r;
}
