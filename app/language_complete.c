#include "language_offers.h"
#include <string.h>

/* What is offered at a caret (app/language_offers.h), as the protocol's list of completions. */

typedef struct teller
{
    const litryn_language_view *view;
    litryn_json_writer *w;
    size_t at; /* The caret's byte. */
    /* The part of an offer's edit that is the same for all of a word, and that word. */
    litryn_vector edit;
    litryn_language_bytes word;
    size_t count;
    litryn_result status;
} teller;

/* What an offer's edit begins with: the bytes of its word, and those before the caret for a client
 * that can tell the two apart. */
static litryn_result begin_edit(teller *t)
{
    const litryn_language_view *view = t->view;
    const litryn_language_bytes word = t->word;
    litryn_json_writer w = {.out = &t->edit, .limit = SIZE_MAX, .status = LITRYN_OK};
    const size_t end = word.start + word.length;
    litryn_vector_clear(&t->edit);
    litryn_result r =
        litryn_json_put(&w, ",\"textEdit\":{\"%s\":", view->client.replaces ? "insert" : "range");
    if (r == LITRYN_OK && view->client.replaces)
    {
        r = litryn_language_put_range(view, &w, word.start, t->at);
        (void)litryn_json_put(&w, ",\"replace\":");
    }
    r = r == LITRYN_OK ? litryn_language_put_range(view, &w, word.start, end) : r;
    (void)litryn_json_put(&w, ",\"newText\":\"");
    return r == LITRYN_OK ? w.status : r;
}

static void tell(void *user, const litryn_language_offer *what)
{
    teller *t = user;
    litryn_json_writer *w = t->w;
    if (!t->edit.length || t->word.start != what->word.start || t->word.length != what->word.length)
    {
        t->word = what->word;
        t->status = t->status == LITRYN_OK ? begin_edit(t) : t->status;
    }
    /* A command's name has its backslash, in the label too, where none is written yet. */
    const char *slash = what->before && what->before[0] == '\\' ? what->before : "";
    (void)litryn_json_put(w, "%s{\"label\":\"", t->count ? "," : "");
    (void)litryn_json_part(w, slash, strlen(slash));
    (void)litryn_json_part(w, what->name, what->length);
    (void)litryn_json_put(w, "\",\"kind\":%u,\"sortText\":\"%06zu\"", (unsigned)what->kind,
                          t->count++);
    if (what->aside && what->aside[0] && t->view->client.described)
    {
        (void)litryn_json_put(w, ",\"labelDetails\":{\"description\":\"%s\"}", what->aside);
    }
    /* An input of a declared command has no line. */
    const bool lined = what->means && what->means[0];
    if (lined || (what->says && what->says[0]))
    {
        (void)litryn_json_put(w, ",\"detail\":\"");
        lined ? litryn_language_put_text(w, what->means, strlen(what->means), false)
              : (void)litryn_json_part(w, what->says, strlen(what->says));
        (void)litryn_json_put(w, "\"");
    }
    if (what->row)
    {
        const bool marked = t->view->client.marked_offer;
        (void)litryn_json_put(w, ",\"documentation\":{\"kind\":\"%s\",\"value\":\"",
                              marked ? "markdown" : "plaintext");
        litryn_language_put_row(w, what->row, marked);
        (void)litryn_json_put(w, "\"}");
    }
    (void)litryn_json_bytes(w, t->edit.data, t->edit.length);
    (void)litryn_json_part(w, what->before, what->before ? strlen(what->before) : 0);
    (void)litryn_json_part(w, what->name, what->length);
    (void)litryn_json_part(w, what->after, what->after ? strlen(what->after) : 0);
    (void)litryn_json_put(w, "\"}}");
}

litryn_result litryn_language_complete(const litryn_language_view *view, const litryn_json *json,
                                       size_t params, litryn_json_writer *w)
{
    litryn_language_caret c;
    litryn_result r = litryn_language_caret_read(view, json, params, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    teller t = {.view = &c.view, .w = w, .at = c.at};
    (void)litryn_json_put(w, "{\"isIncomplete\":false,\"items\":[");
    r = litryn_vector_init(&t.edit, view->allocator, 1, 1);
    r = r == LITRYN_OK
            ? litryn_language_offers(&c, LITRYN_SOUGHT_ANY, (litryn_language_taker){&t, tell})
            : r;
    (void)litryn_json_put(w, "]}");
    r = r == LITRYN_OK ? t.status : r;
    litryn_vector_destroy(&t.edit);
    litryn_language_caret_release(&c);
    return r == LITRYN_OK ? w->status : r;
}
