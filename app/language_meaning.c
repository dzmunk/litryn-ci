#include "language_meaning.h"
#include <string.h>

/* The word at `at`, spelled, for the caller to destroy whether it is or not. */
static litryn_result spell(const litryn_language_view *view, litryn_language_bytes at,
                           litryn_spelling *out)
{
    char *bytes = NULL;
    litryn_spelling_init(out, view->allocator);
    const litryn_result r = litryn_spelling_extend(out, at.length, &bytes);
    return r == LITRYN_OK && at.length
               ? litryn_source_copy(view->source, litryn_source_revision(view->source), at.start,
                                    at.length, bytes)
               : r;
}

const litryn_language_name *litryn_language_next_named(const litryn_language_view *view,
                                                       const char *name,
                                                       litryn_language_search *search)
{
    for (; view->names && search->list < LITRYN_LANGUAGE_LISTS; ++search->list, search->next = 0)
    {
        size_t count = 0;
        search->names = &view->names->lists[search->list];
        const litryn_language_name *found = litryn_language_names_find(search->names, name, &count);
        if (search->next < count)
        {
            return found + search->next++;
        }
    }
    return NULL;
}

litryn_result litryn_language_command_named(const litryn_language_view *view,
                                            litryn_language_bytes name,
                                            litryn_language_command *out)
{
    litryn_spelling spelled;
    *out = (litryn_language_command){0};
    const litryn_result r = spell(view, name, &spelled);
    if (r == LITRYN_OK)
    {
        out->built_in = litryn_command_find((const unsigned char *)spelled.bytes, spelled.length);
    }
    litryn_language_search search = {0};
    const litryn_language_name *found = NULL;
    while (r == LITRYN_OK && !out->built_in && !out->declared &&
           (found = litryn_language_next_named(view, spelled.bytes, &search)))
    {
        out->declared = found->called ? found : NULL;
        out->names = search.names;
    }
    litryn_spelling_destroy(&spelled);
    return r;
}

litryn_result litryn_language_command_at(const litryn_language_view *view,
                                         const litryn_language_place *place,
                                         litryn_language_command *out)
{
    const litryn_result r = litryn_language_command_named(view, place->call.name, out);
    out->valued = place->valued;
    return r;
}

/* The name whose rows hold the options of a command beside the inputs it declares. */
static const char *rows_of(litryn_language_command command)
{
    const bool artwork = command.declared && !strcmp(command.declared->thing, "artwork");
    const bool outline = command.declared && !strcmp(command.declared->thing, "outline");
    return command.built_in && command.valued ? litryn_value_call_context(command.built_in)
           : command.built_in                 ? command.built_in->name
           : artwork                          ? "artwork's use"
           : outline                          ? "declared outline"
                                              : "";
}

const litryn_value_row *litryn_language_next_option(litryn_language_options *o)
{
    const litryn_language_name *declared = o->command.declared;
    const char *context = rows_of(o->command);
    if (!o->turn && declared && o->at < declared->input_count)
    {
        return litryn_language_inputs(o->command.names, declared) + o->at++;
    }
    if (!o->turn)
    {
        *o = (litryn_language_options){.command = o->command, .turn = 1};
    }
    for (; o->turn < 3; ++o->turn, o->at = 0)
    {
        for (const litryn_value_row *row;
             context[0] && (row = litryn_command_option_next(context, strlen(context), &o->at));)
        {
            if (litryn_value_row_in(row, context) == (o->turn == 1))
            {
                return row;
            }
        }
    }
    return NULL;
}

/* How much of `option` is the name that a value is given there, in a `\\let` or, with `inputs`, as
 * an input's default; 0 where none is. */
static size_t name_given(litryn_language_command command, const char *option)
{
    static const char inputs[] = "inputs.";
    const char *name = command.built_in ? command.built_in->name : "";
    if (!strcmp(name, "let"))
    {
        return strcspn(option, ".");
    }
    const size_t before =
        *name && !strncmp(option, inputs, sizeof(inputs) - 1) ? sizeof(inputs) - 1 : 0;
    return before ? before + strcspn(option + before, ".") : 0;
}

const litryn_value_row *litryn_language_option_at(litryn_language_command command,
                                                  const char *option)
{
    if (name_given(command, option))
    {
        /* A part is what it is wherever the record is written. */
        const litryn_value_row *any = litryn_value_matrix_find("value", "value");
        const char *part = strrchr(option, '.');
        const litryn_value_row *row =
            part ? litryn_value_part(any, part + 1, strlen(part + 1)) : NULL;
        return row ? row : any;
    }
    const litryn_language_name *declared = command.declared;
    const size_t first = strcspn(option, ".");
    for (size_t i = 0; declared && i < declared->input_count; ++i)
    {
        const litryn_value_row *row = litryn_language_inputs(command.names, declared) + i;
        if (strlen(row->property) != first || memcmp(row->property, option, first) != 0)
        {
            continue;
        }
        for (const char *part = option + first; row && *part;)
        {
            const size_t length = strcspn(++part, ".");
            row = litryn_value_part(row, part, length);
            part += length;
        }
        return row;
    }
    const char *context = rows_of(command);
    return context[0] ? litryn_command_option(context, strlen(context), option) : NULL;
}

const char *litryn_language_subject(litryn_language_command command)
{
    const char *subject = command.built_in   ? command.built_in->subject
                          : command.declared ? command.declared->subject
                                             : "";
    return subject[0] && litryn_language_option_at(command, subject) ? subject : "";
}

const litryn_value_row *litryn_language_value_at(litryn_language_command command,
                                                 const char *option)
{
    const litryn_value_row *row = litryn_language_option_at(command, option);
    return row && litryn_value_row_in(row, LITRYN_VALUE_EDGE) && name_given(command, option)
               ? litryn_value_matrix_find("value", "value")
               : row;
}

bool litryn_language_takes(const litryn_language_place *place, const litryn_value_row *row,
                           const char *thing, unsigned kinds)
{
    const bool number = !strcmp(thing, "number");
    return thing[0] && litryn_value_row_names(row, thing) && (number || !place->reckoned) &&
           (!number || !kinds || place->reckoned || (row->kinds & kinds));
}

/* The kinds of command that stand once in a body and are in this one, beside the call whose name
 * the caret is in: a figure's picture, and its caption or a table's. */
static litryn_result there_already(const litryn_language_view *view,
                                   const litryn_language_place *place, unsigned stands,
                                   unsigned *out)
{
    const unsigned pictures = LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE;
    const litryn_language_call *last = place->around.data;
    const size_t body =
        place->around.length ? last[place->around.length - 1].body : LITRYN_SYNTAX_NONE;
    const bool figure = stands == LITRYN_HOLDS_FIGURE;
    litryn_language_calls calls = litryn_language_calls_in(view->syntax, body);
    litryn_language_call call;
    litryn_result r = LITRYN_OK;
    *out = 0;
    while (r == LITRYN_OK && (figure || stands == LITRYN_HOLDS_ROWS) &&
           litryn_language_next_call(&calls, &call))
    {
        litryn_language_command command;
        r = litryn_language_command_named(view, call.name, &command);
        const unsigned is = command.built_in   ? (unsigned)command.built_in->stands
                            : command.declared ? (unsigned)command.declared->stands
                                               : 0;
        if (call.name.start != place->word.start)
        {
            *out |= is & LITRYN_STANDS_CAPTION ? LITRYN_STANDS_CAPTION : 0;
            *out |= figure && (is & pictures) ? pictures : 0;
        }
    }
    return r;
}

litryn_result litryn_language_standing(const litryn_language_view *view,
                                       const litryn_language_place *place,
                                       litryn_command_place *out)
{
    const litryn_language_call *calls = place->around.data;
    litryn_result r = LITRYN_OK;
    *out = litryn_command_root();
    for (size_t i = 0; r == LITRYN_OK && i < place->around.length; ++i)
    {
        litryn_language_command command;
        r = litryn_language_command_named(view, calls[i].name, &command);
        /* What a name that is not known holds is not known. */
        const unsigned holds = command.built_in       ? (unsigned)command.built_in->holds
                               : command.declared     ? (unsigned)command.declared->holds
                               : calls[i].name.length ? (unsigned)LITRYN_HOLDS_BLOCKS
                                                      : (unsigned)LITRYN_HOLDS_MARGIN;
        *out = litryn_command_within(
            *out, holds, command.built_in && !strcmp(command.built_in->name, "artwork"));
    }
    unsigned there = 0;
    r = r == LITRYN_OK ? there_already(view, place, out->stands, &there) : r;
    out->stands &= ~there;
    return r;
}

litryn_result litryn_language_inside(const litryn_language_view *view,
                                     const litryn_language_place *place,
                                     litryn_language_command *out)
{
    /* An artwork stands at the root, so a body in it is a body of the first call. */
    const litryn_language_call *in = place->around.length ? place->around.data : &place->call;
    *out = (litryn_language_command){0};
    if (!litryn_language_spells(view->source, in->name,
                                place->around.length ? "artwork" : "command"))
    {
        return LITRYN_OK;
    }
    const litryn_language_bytes name = litryn_language_value(view->source, view->syntax, in, NULL);
    litryn_result r = name.length ? litryn_language_command_named(view, name, out) : LITRYN_OK;
    if (out->built_in)
    {
        *out = (litryn_language_command){0};
    }
    return r;
}

litryn_result litryn_language_input_at(const litryn_language_view *view,
                                       const litryn_language_place *place,
                                       const litryn_value_row **out)
{
    litryn_language_command in;
    *out = NULL;
    const litryn_result r = litryn_language_inside(view, place, &in);
    for (size_t i = 0; r == LITRYN_OK && in.declared && !*out && i < in.declared->input_count; ++i)
    {
        const litryn_value_row *input = litryn_language_inputs(in.names, in.declared) + i;
        *out = litryn_language_spells(view->source, place->word, input->property) ? input : NULL;
    }
    return r;
}

litryn_result litryn_language_name_at(const litryn_language_view *view,
                                      const litryn_language_place *place,
                                      const litryn_value_row *row, const litryn_language_name **out)
{
    litryn_spelling spelled;
    *out = NULL;
    const litryn_result r = spell(view, place->word, &spelled);
    litryn_language_search search = {0};
    const litryn_language_name *found = NULL;
    while (r == LITRYN_OK && !*out &&
           (found = litryn_language_next_named(view, spelled.bytes, &search)))
    {
        const bool fits = !row || litryn_language_takes(place, row, found->thing, found->kinds);
        *out = fits ? found : NULL;
    }
    litryn_spelling_destroy(&spelled);
    return r;
}

litryn_result litryn_language_with_names(const litryn_language_view *view,
                                         litryn_language_view *out)
{
    *out = *view;
    return view->host.names ? view->host.names(view->host.user, &out->names) : LITRYN_OK;
}

const char *litryn_language_said(const litryn_language_name *name)
{
    static const struct
    {
        unsigned kinds;
        const char *said;
    } numbers[] = {{1u << LITRYN_VALUE_LENGTH | 1u << LITRYN_VALUE_EM, "length"},
                   {1u << LITRYN_VALUE_RATIO, "percentage"},
                   {1u << LITRYN_VALUE_ANGLE, "angle"}};

    for (size_t i = 0; i < sizeof(numbers) / sizeof(*numbers); ++i)
    {
        if (name->kinds & numbers[i].kinds)
        {
            return numbers[i].said;
        }
    }
    return !strcmp(name->thing, "place") ? "element" : name->thing[0] ? name->thing : "command";
}

void litryn_language_put_text(litryn_json_writer *w, const char *text, size_t length, bool marked)
{
    for (const char *end = text + length; text != end;)
    {
        const char *mark = marked ? NULL : memchr(text, '`', (size_t)(end - text));
        (void)litryn_json_part(w, text, (size_t)((mark ? mark : end) - text));
        text = mark ? mark + 1 : end;
    }
}

/* What an option takes, without where the language's specification says more of it. */
static void put_expected(litryn_json_writer *w, const char *expected, bool marked)
{
    static const char elsewhere[] = " (LANGUAGE";
    for (const char *from = expected; from;)
    {
        const char *to = strstr(from, elsewhere);
        litryn_language_put_text(w, from, to ? (size_t)(to - from) : strlen(from), marked);
        to = to ? strchr(to, ')') : NULL;
        from = to ? to + 1 : NULL;
    }
}

void litryn_language_put_row(litryn_json_writer *w, const litryn_value_row *row, bool marked)
{
    const bool words = row->words[0] && !row->expected[0];
    (void)litryn_json_put(w, "Takes ");
    if (words)
    {
        (void)litryn_json_put(w, "one of: ");
    }
    put_expected(w, words ? row->words : row->expected, marked);
    (void)litryn_json_put(w, ".");
    const char *unwritten = row->default_value.text;
    const bool required = !strncmp(unwritten, "required", strlen("required"));
    const char *mark = marked && row->default_value.kind == LITRYN_VALUE_DEFAULT_WRITTEN ? "`" : "";
    if (unwritten[0])
    {
        (void)litryn_json_put(w, "\\n\\n%s%s", required ? "It is " : "Default: ", mark);
        litryn_language_put_text(w, unwritten, strlen(unwritten), marked);
        (void)litryn_json_put(w, "%s.", mark);
    }
}
