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
    return arguments != LITRYN_SYNTAX_NONE &&
           litryn_language_entry(view->source, view->syntax, arguments, name, SIZE_MAX) !=
               LITRYN_SYNTAX_NONE;
}

/* The call: its subject, every input of a declared command, and of a built-in one's many options
 * those it has to be given and those written in `arguments`. */
static litryn_result spell_call(const litryn_language_view *view, litryn_language_command command,
                                size_t arguments, call_text *out)
{
    const char *name = command.built_in ? command.built_in->name : command.declared->name;
    const char *subject = litryn_language_subject(command);
    *out = (call_text){.more = litryn_language_gives_names(command)};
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
        const bool input = !options.rows.command;
        /* A colour's parts have to be given to the kind of colour they are of. */
        const bool shown = input ||
                           (row->default_value.kind == LITRYN_VALUE_DEFAULT_REQUIRED &&
                            !litryn_value_row_in(row, LITRYN_VALUE_COLOUR)) ||
                           written(view, arguments, row->property);
        out->more = out->more || !shown;
        r = shown ? add_option(out, row->property, true) : r;
    }
    r = r == LITRYN_OK && out->more ? add_option(out, ellipsis, false) : r;
    return r == LITRYN_OK ? litryn_spelling_add(&out->text, ")") : r;
}

/* Describe the catalogue's placement classes. A form names the first argument even when it can
 * be omitted. The corresponding option below says which values are required. */
static const char *placement(litryn_stands where)
{
    switch (where)
    {
        case LITRYN_STANDS_DECLARATION:
            return "at the file root";
        case LITRYN_STANDS_PAGE:
            return "at the root, in a spread or in a paginate";
        case LITRYN_STANDS_SPREAD:
            return "at the root or in a paginate";
        case LITRYN_STANDS_FRAME:
            return "on a page or in a drawing";
        case LITRYN_STANDS_PICTURE:
            return "on a page, in a drawing, in text or in a figure";
        case LITRYN_STANDS_SHAPE:
            return "on a page, in a drawing, in text or as an outline";
        case LITRYN_STANDS_INLINE:
            return "within a line of text";
        case LITRYN_STANDS_FOOTNOTE:
            return "in body text outside notes, headers and footers";
        case LITRYN_STANDS_ENDNOTE:
            return "in text outside notes";
        case LITRYN_STANDS_BODY:
            return "in an artwork's text";
        case LITRYN_STANDS_ITEM:
            return "inside \\list";
        case LITRYN_STANDS_ROW:
            return "inside \\table";
        case LITRYN_STANDS_CELL:
            return "inside \\row";
        case LITRYN_STANDS_CAPTION:
            return "inside \\figure or \\table";
        case LITRYN_STANDS_SEGMENT:
            return "inside \\path";
        case LITRYN_STANDS_COLOUR:
            return "as a colour value";
        case LITRYN_STANDS_GRADIENT:
            return "as a paint value";
        case LITRYN_STANDS_CHOICE:
            return "in an inputs record";
        case LITRYN_STANDS_BREAK:
            return "between paragraphs outside headers and footers";
        case LITRYN_STANDS_EQUATION:
            return "in text outside headings and captions";
        case LITRYN_STANDS_TABLE:
            return "among paragraphs outside table cells";
        case LITRYN_STANDS_LIST:
        case LITRYN_STANDS_BLANKLINE:
        case LITRYN_STANDS_BLOCK:
            return "among paragraphs in a text body";
        default:
            return "as a value";
    }
}

bool litryn_language_lookup(litryn_json_writer *w, const char *name, const char *option)
{
    const litryn_built_in_command *entry =
        litryn_command_find((const unsigned char *)name, strlen(name));
    if (!entry)
    {
        return false;
    }
    const litryn_language_command command = {.built_in = entry};
    if (option)
    {
        const litryn_value_row *row = litryn_language_option_at(command, option);
        if (!row)
        {
            return false;
        }
        litryn_json_put(w, "\\%s   %s\n%s\nTakes %s\nDefault: %s\n", name, option, row->means,
                        row->expected[0] ? row->expected : row->words, row->default_value.text);
        litryn_json_put(w, "\nExample\n  %s\n", entry->example);
        return true;
    }
    call_text call;
    const litryn_language_view view = {.allocator = w->out->allocator};
    const litryn_result r = spell_call(&view, command, LITRYN_SYNTAX_NONE, &call);
    if (r != LITRYN_OK)
    {
        w->status = r;
    }
    else
    {
        litryn_json_bytes(w, call.text.bytes, call.text.length - (call.any ? 0 : 2));
        litryn_json_put(w, "%s\n%s\nPlace: %s\n", entry->holds ? "{…}" : "", entry->means,
                        placement(entry->stands));
    }
    litryn_spelling_destroy(&call.text);
    litryn_language_options options = {.command = command};
    bool first = true;
    for (const litryn_value_row *row; (row = litryn_language_next_option(&options));)
    {
        if (strpbrk(row->property, ".["))
        {
            continue;
        }
        if (first)
        {
            litryn_json_put(w, "\nOptions (ask for one by name for its accepted values)\n");
            first = false;
        }
        const char *value = row->default_value.text;
        litryn_json_put(w, "  %s  %s%s%s%s\n", row->property, row->means, *value ? " [" : "", value,
                        *value ? "]" : "");
    }
    litryn_json_put(w, "\nExample\n  %s\n", entry->example);
    return true;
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
static void put_parameter(const litryn_language_caret *c, litryn_json_writer *w,
                          const litryn_value_row *row)
{
    const bool marked = c->view.client.marked_call;
    /* It is one of the call's own list, whose value the caret stands in however deep. */
    const char *name = litryn_language_gives_names(c->command) ? "name" : c->option.bytes;
    const char *subject = litryn_language_subject(c->command);
    const size_t length = strcspn(name, ".");
    const bool unnamed = strlen(subject) == length && !strncmp(subject, name, length) &&
                         !written(&c->view, c->place.call.arguments, subject);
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
    litryn_language_caret c;
    call_text call;
    litryn_result r = litryn_language_caret_read(asked, json, params, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!c.command.built_in && !c.command.declared)
    {
        litryn_language_caret_release(&c);
        return litryn_json_put(w, "null");
    }
    r = spell_call(&c.view, c.command, c.place.call.arguments, &call);
    (void)litryn_json_put(w, "{\"signatures\":[{\"label\":\"");
    (void)litryn_json_part(w, call.text.bytes, call.text.length);
    (void)litryn_json_put(w, "\"");
    if (c.command.built_in)
    {
        const char *means = c.command.built_in->means;
        (void)litryn_json_put(w, ",\"documentation\":");
        begin_documentation(w, c.view.client.marked_call);
        litryn_language_put_text(w, means, strlen(means), c.view.client.marked_call);
        (void)litryn_json_put(w, "\"}");
    }
    (void)litryn_json_put(w, ",\"parameters\":[");
    const litryn_value_row *row =
        c.option.length ? litryn_language_option_at(c.command, c.option.bytes) : NULL;
    if (row)
    {
        put_parameter(&c, w, row);
    }
    (void)litryn_json_put(w, "]}],\"activeSignature\":0,\"activeParameter\":0}");
    litryn_spelling_destroy(&call.text);
    litryn_language_caret_release(&c);
    return r == LITRYN_OK ? w->status : r;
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
        (void)litryn_json_put(w, "\\n\\nFor example, ");
        put_code(w, command.built_in->example, strlen(command.built_in->example), marked);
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
    litryn_language_caret c;
    litryn_language_word on;
    litryn_result r = litryn_language_caret_read(asked, json, params, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool marked = c.view.client.marked_name;
    r = litryn_language_caret_word(&c, &on);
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
            r = put_command(&c.view, w, on.command);
        }
        if (name)
        {
            put_thing(w, name, marked);
        }
        (void)litryn_json_put(w, "\"}");
        const litryn_language_bytes word = c.place.word;
        if (r == LITRYN_OK && word.length)
        {
            (void)litryn_json_put(w, ",\"range\":");
            r = litryn_language_put_range(&c.view, w, word.start, word.start + word.length);
        }
        (void)litryn_json_put(w, "}");
    }
    litryn_language_caret_release(&c);
    return r == LITRYN_OK ? w->status : r;
}
