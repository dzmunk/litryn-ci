#include "language_meaning.h"
#include <string.h>

/* What stands at a caret, said in a few lines: the command, the option or the name there, and
 * while a call is being written, how it goes and what the option at the caret takes. */

/* `length` bytes as code: in Markdown between backticks, more of them than stand together in it. */
static void put_code(litryn_json_writer *w, const char *text, size_t length, bool marked)
{
    size_t longest = 0;
    size_t run = 0;
    for (size_t i = 0; i < length; ++i)
    {
        run = text[i] == '`' ? run + 1 : 0;
        longest = run > longest ? run : longest;
    }
    const char *space = marked && longest ? " " : "";
    for (size_t i = 0; marked && i <= longest; ++i)
    {
        (void)litryn_json_put(w, "`");
    }
    (void)litryn_json_put(w, "%s", space);
    (void)litryn_json_part(w, text, length);
    (void)litryn_json_put(w, "%s", space);
    for (size_t i = 0; marked && i <= longest; ++i)
    {
        (void)litryn_json_put(w, "`");
    }
}

/* What a command is called as a call: `\name(subject, option: …, …)`. */
typedef struct call_text
{
    litryn_spelling text;
    bool any, more; /* An option is in it; there are others. */
} call_text;

static const char ellipsis[] = "\xe2\x80\xa6";

static litryn_result add_option(call_text *c, const char *name, bool labelled)
{
    litryn_result r = c->any ? litryn_spelling_add(&c->text, ", ") : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_spelling_add(&c->text, name) : r;
    r = r == LITRYN_OK && labelled ? litryn_spelling_add(&c->text, ": ") : r;
    r = r == LITRYN_OK && labelled ? litryn_spelling_add(&c->text, ellipsis) : r;
    c->any = true;
    return r;
}

/* Whether the option list `arguments` holds an entry called `name`. */
static bool written(const litryn_language_view *view, size_t arguments, const char *name)
{
    return litryn_language_entry(view->source, view->syntax, arguments, name, SIZE_MAX) !=
           LITRYN_SYNTAX_NONE;
}

/* Whether each option of a command is a name it gives. */
static bool gives_names(litryn_language_command command)
{
    return command.built_in && !strcmp(command.built_in->name, "let");
}

/* The call: its subject, every input of a declared command, and of a built-in one's many options
 * those it has to be given and those written in `arguments`. */
static litryn_result spell_call(const litryn_language_view *view, litryn_language_command command,
                                size_t arguments, call_text *out)
{
    const char *name = command.built_in ? command.built_in->name : command.declared->name;
    const char *subject = litryn_language_subject(command);
    *out = (call_text){.more = gives_names(command)};
    litryn_spelling_init(&out->text, view->allocator);
    litryn_result r = litryn_spelling_add(&out->text, "\\");
    r = r == LITRYN_OK ? litryn_spelling_add(&out->text, name) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&out->text, "(") : r;
    r = r == LITRYN_OK && out->more ? add_option(out, "name", true) : r;
    const bool named = subject[0] && written(view, arguments, subject);
    r = r == LITRYN_OK && subject[0] ? add_option(out, subject, named) : r;
    litryn_language_options options = {.command = command};
    for (const litryn_value_row *row;
         r == LITRYN_OK && (row = litryn_language_next_option(&options));)
    {
        if (strpbrk(row->property, ".[") || !strcmp(row->property, subject))
        {
            continue;
        }
        /* A colour's parts have to be given to the kind of colour they are of. */
        const bool shown = (command.declared && !options.turn) ||
                           (row->default_value.kind == LITRYN_VALUE_DEFAULT_REQUIRED &&
                            !litryn_value_row_in(row, LITRYN_VALUE_COLOUR)) ||
                           written(view, arguments, row->property);
        out->more = out->more || !shown;
        r = shown ? add_option(out, row->property, true) : r;
    }
    r = r == LITRYN_OK && out->more ? add_option(out, ellipsis, false) : r;
    return r == LITRYN_OK ? litryn_spelling_add(&out->text, ")") : r;
}

/* What the caret of a request is part of. */
typedef struct under
{
    litryn_language_view view; /* With the names. */
    litryn_language_place place;
    litryn_language_command command; /* The one in whose option list it stands, */
    litryn_spelling option;          /* and the option there whose name or value it is in; "". */
    bool labelled;                   /* The word there is an option's name. */
} under;

static void release(under *u)
{
    litryn_spelling_destroy(&u->option);
    litryn_language_place_release(&u->place);
}

static litryn_result spell_option(under *u)
{
    const litryn_language_place *place = &u->place;
    char *bytes = NULL;
    litryn_result r = litryn_spelling_add(&u->option, place->option.length ? place->option.bytes
                                                      : place->first && !u->labelled
                                                          ? litryn_language_subject(u->command)
                                                          : "");
    if (!u->labelled)
    {
        return r;
    }
    r = r == LITRYN_OK && u->option.length ? litryn_spelling_add(&u->option, ".") : r;
    r = r == LITRYN_OK ? litryn_spelling_extend(&u->option, place->word.length, &bytes) : r;
    return r == LITRYN_OK
               ? litryn_source_copy(u->view.source, litryn_source_revision(u->view.source),
                                    place->word.start, place->word.length, bytes)
               : r;
}

/* Reads what is there; a failure leaves nothing to release. */
static litryn_result look(const litryn_language_view *asked, const litryn_json *json, size_t params,
                          under *out)
{
    size_t at = 0;
    *out = (under){.view = *asked};
    litryn_language_place *place = &out->place;
    litryn_result r = litryn_language_position(asked, json, params, &at);
    r = r == LITRYN_OK
            ? litryn_language_place_at(asked->allocator, asked->source, asked->syntax, at, place)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool listed = place->list != LITRYN_SYNTAX_NONE;
    litryn_spelling_init(&out->option, asked->allocator);
    out->labelled = place->spot == LITRYN_LANGUAGE_OPTION && place->word.length &&
                    litryn_language_labelled(asked->source, place->word);
    r = listed || place->spot != LITRYN_LANGUAGE_NOWHERE
            ? litryn_language_with_names(asked, &out->view)
            : r;
    r = r == LITRYN_OK && listed ? litryn_language_command_at(&out->view, place, &out->command) : r;
    r = r == LITRYN_OK && listed ? spell_option(out) : r;
    if (r != LITRYN_OK)
    {
        release(out);
    }
    return r;
}

static void begin_documentation(litryn_json_writer *w, bool marked)
{
    (void)litryn_json_put(w, "{\"kind\":\"%s\",\"value\":\"", marked ? "markdown" : "plaintext");
}

/* What an option is for and what it takes. */
static void put_option(litryn_json_writer *w, const litryn_value_row *row, bool marked)
{
    litryn_language_put_text(w, row->means, strlen(row->means), marked);
    (void)litryn_json_put(w, row->means[0] ? "\\n\\n" : "");
    litryn_language_put_row(w, row, marked);
}

/* The option the caret stands in, as the one parameter there is to know of. */
static void put_parameter(const under *u, litryn_json_writer *w, const litryn_value_row *row)
{
    const bool marked = u->view.client.marked_call;
    /* It is one of the call's own list, whose value the caret stands in however deep. */
    const char *name = gives_names(u->command) ? "name" : u->option.bytes;
    const char *subject = litryn_language_subject(u->command);
    const size_t length = strcspn(name, ".");
    const bool unnamed = strlen(subject) == length && !strncmp(subject, name, length) &&
                         !written(&u->view, u->place.call.arguments, subject);
    (void)litryn_json_put(w, "{\"label\":\"");
    (void)litryn_json_part(w, name, length);
    (void)litryn_json_put(w, "%s%s\",\"documentation\":", unnamed ? "" : ": ",
                          unnamed ? "" : ellipsis);
    begin_documentation(w, marked);
    put_option(w, row, marked);
    (void)litryn_json_put(w, "\"}}");
}

litryn_result litryn_language_call_help(const litryn_language_view *asked, const litryn_json *json,
                                        size_t params, litryn_json_writer *w)
{
    under u;
    call_text call;
    litryn_result r = look(asked, json, params, &u);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!u.command.built_in && !u.command.declared)
    {
        release(&u);
        return litryn_json_put(w, "null");
    }
    r = spell_call(&u.view, u.command, u.place.call.arguments, &call);
    (void)litryn_json_put(w, "{\"signatures\":[{\"label\":\"");
    (void)litryn_json_part(w, call.text.bytes, call.text.length);
    (void)litryn_json_put(w, "\"");
    if (u.command.built_in)
    {
        const char *means = u.command.built_in->means;
        (void)litryn_json_put(w, ",\"documentation\":");
        begin_documentation(w, u.view.client.marked_call);
        litryn_language_put_text(w, means, strlen(means), u.view.client.marked_call);
        (void)litryn_json_put(w, "\"}");
    }
    (void)litryn_json_put(w, ",\"parameters\":[");
    const litryn_value_row *row =
        u.option.length ? litryn_language_option_at(u.command, u.option.bytes) : NULL;
    if (row)
    {
        put_parameter(&u, w, row);
    }
    (void)litryn_json_put(w, "]}],\"activeSignature\":0,\"activeParameter\":0}");
    litryn_spelling_destroy(&call.text);
    release(&u);
    return r == LITRYN_OK ? w->status : r;
}

/* What the word under the caret is: a command, a name or, with what it is called, an option. */
typedef struct pointed
{
    litryn_language_command command;
    const litryn_language_name *name;
    const litryn_value_row *row;
    const char *option;
} pointed;

static litryn_result point(const under *u, pointed *out)
{
    const litryn_language_view *view = &u->view;
    const litryn_language_place *place = &u->place;
    const litryn_language_bytes word = place->word;
    litryn_result r = LITRYN_OK;
    *out = (pointed){0};
    const litryn_value_row *row = !u->option.length || place->called ? NULL
                                  : u->labelled
                                      ? litryn_language_option_at(u->command, u->option.bytes)
                                      : litryn_language_value_at(u->command, u->option.bytes);
    const bool given = u->labelled && gives_names(u->command) && !place->option.length;
    if (word.length && place->called)
    {
        r = litryn_language_command_named(view, word, &out->command);
        out->command.valued = place->spot == LITRYN_LANGUAGE_VALUE;
    }
    else if (word.length && (given || (row && !u->labelled)))
    {
        r = litryn_language_name_at(view, place, given ? NULL : row, &out->name);
    }
    if (r != LITRYN_OK || out->command.built_in || out->command.declared || out->name || given)
    {
        return r;
    }
    r = word.length && !u->labelled ? litryn_language_input_at(view, place, &out->row) : r;
    out->option = out->row ? out->row->property : u->option.bytes;
    out->row = out->row ? out->row : row;
    return r;
}

/* The call of a command, and what it is or stands for. */
static litryn_result put_command(const litryn_language_view *view, litryn_json_writer *w,
                                 litryn_language_command command)
{
    call_text call;
    const bool marked = view->client.marked_name;
    const litryn_result r = spell_call(view, command, LITRYN_SYNTAX_NONE, &call);
    if (r == LITRYN_OK)
    {
        /* One that takes no options is written without a list. */
        put_code(w, call.text.bytes, call.text.length - (call.any ? 0 : 2), marked);
    }
    litryn_spelling_destroy(&call.text);
    if (command.built_in)
    {
        (void)litryn_json_put(w, "\\n\\n");
        litryn_language_put_text(w, command.built_in->means, strlen(command.built_in->means),
                                 marked);
    }
    if (command.built_in && !strcmp(command.built_in->name, "lua"))
    {
        (void)litryn_json_put(w, "\\n\\nLua is not run here. It is run where the document is made "
                                 "into pages, once whoever makes them trusts it.");
    }
    return r;
}

/* What a name of the document's names, and what it stands for. */
static void put_thing(litryn_json_writer *w, const litryn_language_name *name, bool marked)
{
    (void)litryn_json_put(w, ": %s", litryn_language_said(name));
    if (name->says[0])
    {
        (void)litryn_json_put(w, "\\n\\n");
        put_code(w, name->says, strlen(name->says), marked);
    }
}

litryn_result litryn_language_hover(const litryn_language_view *asked, const litryn_json *json,
                                    size_t params, litryn_json_writer *w)
{
    under u;
    pointed on;
    litryn_result r = look(asked, json, params, &u);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool marked = u.view.client.marked_name;
    r = point(&u, &on);
    const litryn_language_name *name = on.name ? on.name : on.command.declared;
    if (r == LITRYN_OK && !on.command.built_in && !name && !on.row)
    {
        r = litryn_json_put(w, "null");
    }
    else if (r == LITRYN_OK)
    {
        (void)litryn_json_put(w, "{\"contents\":");
        begin_documentation(w, marked);
        if (on.row)
        {
            put_code(w, on.option, strlen(on.option), marked);
            (void)litryn_json_put(w, "\\n\\n");
            put_option(w, on.row, marked);
        }
        else if (on.name)
        {
            put_code(w, name->name, strlen(name->name), marked);
        }
        else
        {
            r = put_command(&u.view, w, on.command);
        }
        if (name)
        {
            put_thing(w, name, marked);
        }
        (void)litryn_json_put(w, "\"}");
        const litryn_language_bytes word = u.place.word;
        if (r == LITRYN_OK && word.length)
        {
            (void)litryn_json_put(w, ",\"range\":");
            r = litryn_language_put_range(&u.view, w, word.start, word.start + word.length);
        }
        (void)litryn_json_put(w, "}");
    }
    release(&u);
    return r == LITRYN_OK ? w->status : r;
}
