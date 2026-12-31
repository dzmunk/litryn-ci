#include "language_meaning.h"
#include "publishing.h"
#include <string.h>

/* The word at `at`, spelled, for the caller to destroy whether it is or not. */
static litryn_result spell(const litryn_language_view *view, litryn_language_bytes at,
                           litryn_spelling *out)
{
    litryn_spelling_init(out, view->allocator);
    return litryn_language_spell(view->source, at, out);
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

const litryn_language_name *litryn_language_each_name(const litryn_language_view *view,
                                                      size_t *list, size_t *at)
{
    for (; view->names && *list < LITRYN_LANGUAGE_LISTS; ++*list, *at = 0)
    {
        const litryn_language_names *names = &view->names->lists[*list];
        while (*at < names->all.length)
        {
            const litryn_language_name *name =
                (const litryn_language_name *)names->all.data + (*at)++;
            litryn_language_search search = {0};
            const litryn_language_name *known;
            while ((known = litryn_language_next_named(view, name->name, &search)) &&
                   search.list < *list && strcmp(known->thing, name->thing))
            {
            }
            if (search.list == *list)
            {
                return name;
            }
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
    if (declared && o->input < declared->input_count)
    {
        return litryn_language_inputs(o->command.names, declared) + o->input++;
    }
    if (!o->rows.command)
    {
        const char *context = rows_of(o->command);
        o->rows = litryn_command_options_of(context, strlen(context));
    }
    return o->rows.length ? litryn_command_options_next(&o->rows) : NULL;
}

size_t litryn_language_name_given(litryn_language_command command, const char *option)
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

bool litryn_language_typed(litryn_language_command command, const char *option)
{
    const size_t given = litryn_language_name_given(command, option);
    return given && !option[given] && !litryn_language_gives_names(command);
}

const char *litryn_language_next_type(unsigned *at)
{
    /* A choice is written as a call. */
    *at += *at == LITRYN_PUBLISHING_INPUT_CHOICE;
    return *at <= LITRYN_PUBLISHING_INPUT_GEOMETRY
               ? litryn_publishing_input_type((unsigned char)(*at)++)
               : NULL;
}

const litryn_value_row *litryn_language_option_at(litryn_language_command command,
                                                  const char *option)
{
    if (litryn_language_name_given(command, option))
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
    return row && litryn_value_row_in(row, LITRYN_VALUE_EDGE) &&
                   litryn_language_name_given(command, option)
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

/* What the body of `call` holds, `command` what it calls. */
static unsigned holds_of(const litryn_language_call *call, const litryn_language_command *command)
{
    /* What a name that is not known holds is not known. */
    return command->built_in   ? (unsigned)command->built_in->holds
           : command->declared ? (unsigned)command->declared->holds
           : call->name.length ? (unsigned)LITRYN_HOLDS_BLOCKS
           : call->script      ? (unsigned)LITRYN_HOLDS_TITLE
                               : (unsigned)LITRYN_HOLDS_MARGIN;
}

litryn_result litryn_language_refuser(const litryn_language_view *view,
                                      const litryn_language_place *place, unsigned kind,
                                      const litryn_language_call **out)
{
    const litryn_language_call *calls = place->around.data;
    litryn_result r = LITRYN_OK;
    *out = NULL;
    for (size_t i = place->around.length; r == LITRYN_OK && !*out && i-- > 0;)
    {
        litryn_language_command command;
        r = litryn_language_command_named(view, calls[i].name, &command);
        *out = r == LITRYN_OK && !(holds_of(&calls[i], &command) & kind) ? &calls[i] : NULL;
    }
    return r;
}

litryn_result litryn_language_standing(const litryn_language_view *view,
                                       const litryn_language_place *place, bool beside,
                                       litryn_command_place *out)
{
    const litryn_language_call *calls = place->around.data;
    litryn_result r = LITRYN_OK;
    *out = litryn_command_root();
    for (size_t i = 0; r == LITRYN_OK && i < place->around.length; ++i)
    {
        litryn_language_command command;
        r = litryn_language_command_named(view, calls[i].name, &command);
        *out =
            litryn_command_within(*out, holds_of(&calls[i], &command),
                                  command.built_in && !strcmp(command.built_in->name, "artwork"));
    }
    unsigned there = 0;
    r = r == LITRYN_OK && beside ? there_already(view, place, out->stands, &there) : r;
    out->stands &= ~there;
    return r;
}

bool litryn_language_declaring(const litryn_language_view *view, const litryn_language_place *place,
                               litryn_language_call *out)
{
    /* An artwork stands at the root, so a body in it is a body of the first call. */
    const bool body = place->around.length != 0;
    const char *option = place->option.bytes;
    *out = body ? *(const litryn_language_call *)place->around.data : place->call;
    return litryn_language_spells(view->source, out->name, body ? "artwork" : "command") &&
           (body || !strcmp(option, "value") || !strcmp(option, "subject"));
}

litryn_result litryn_language_inside(const litryn_language_view *view,
                                     const litryn_language_place *place,
                                     litryn_language_command *out)
{
    litryn_language_call in;
    *out = (litryn_language_command){0};
    if (!litryn_language_declaring(view, place, &in))
    {
        return LITRYN_OK;
    }
    const litryn_language_bytes name = litryn_language_value(view->source, view->syntax, &in, NULL);
    litryn_result r = name.length ? litryn_language_command_named(view, name, out) : LITRYN_OK;
    if (out->built_in)
    {
        *out = (litryn_language_command){0};
    }
    return r;
}

/* The input of the artwork or command round a caret called as the word there is spelled; NULL for
 * none. */
static litryn_result input_at(const litryn_language_view *view, const litryn_language_place *place,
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

bool litryn_language_gives_names(litryn_language_command command)
{
    return command.built_in && !strcmp(command.built_in->name, "let");
}

static litryn_result spell_option(litryn_language_caret *c)
{
    const litryn_language_place *place = &c->place;
    litryn_result r = litryn_spelling_add(&c->option, place->option.length ? place->option.bytes
                                                      : place->first && !c->labelled
                                                          ? litryn_language_subject(c->command)
                                                          : "");
    if (!c->labelled)
    {
        return r;
    }
    r = r == LITRYN_OK && c->option.length ? litryn_spelling_add(&c->option, ".") : r;
    return r == LITRYN_OK ? litryn_language_spell(c->view.source, place->word, &c->option) : r;
}

litryn_result litryn_language_caret_at(const litryn_language_view *asked, size_t at,
                                       litryn_language_caret *out)
{
    *out = (litryn_language_caret){.view = *asked, .at = at};
    litryn_language_place *place = &out->place;
    litryn_result r =
        litryn_language_place_at(asked->allocator, asked->source, asked->syntax, at, place);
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
        litryn_language_caret_release(out);
    }
    return r;
}

litryn_result litryn_language_caret_read(const litryn_language_view *asked, const litryn_json *json,
                                         size_t params, litryn_language_caret *out)
{
    size_t at = 0;
    const litryn_result r =
        litryn_language_position(asked, json, litryn_json_member(json, params, "position"), &at);
    return r == LITRYN_OK ? litryn_language_caret_at(asked, at, out) : r;
}

void litryn_language_caret_release(litryn_language_caret *c)
{
    litryn_spelling_destroy(&c->option);
    litryn_language_place_release(&c->place);
}

const litryn_value_row *litryn_language_caret_row(const litryn_language_caret *c)
{
    return !c->option.length || c->place.called ? NULL
           : c->labelled ? litryn_language_option_at(c->command, c->option.bytes)
                         : litryn_language_value_at(c->command, c->option.bytes);
}

/* Whether the word at the caret is one that the option of `row` has itself; in a sum or a product
 * none is. */
static litryn_result own_word(const litryn_language_caret *c, const litryn_value_row *row,
                              bool *out)
{
    litryn_spelling word;
    unsigned at = 0;
    *out = false;
    if (c->place.reckoned)
    {
        return LITRYN_OK;
    }
    const litryn_result r = spell(&c->view, c->place.word, &word);
    *out = r == LITRYN_OK && strcmp(row->words, "*") != 0 && litryn_value_row_word(row, word.bytes);
    for (const char *type; r == LITRYN_OK && !*out &&
                           litryn_language_typed(c->command, c->option.bytes) &&
                           (type = litryn_language_next_type(&at));)
    {
        *out = !strcmp(type, word.bytes);
    }
    litryn_spelling_destroy(&word);
    return r;
}

litryn_result litryn_language_caret_word(const litryn_language_caret *c, litryn_language_word *out)
{
    const litryn_language_view *view = &c->view;
    const litryn_language_place *place = &c->place;
    const bool used = place->word.length && !c->labelled;
    const litryn_value_row *row = litryn_language_caret_row(c);
    const bool given =
        c->labelled && litryn_language_gives_names(c->command) && !place->option.length;
    litryn_result r = LITRYN_OK;
    *out = (litryn_language_word){0};
    if (used && place->called)
    {
        r = litryn_language_command_named(view, place->word, &out->command);
        out->command.valued = place->spot == LITRYN_LANGUAGE_VALUE;
    }
    if (r != LITRYN_OK || out->command.built_in)
    {
        return r;
    }
    /* The option's own words go first, then an artwork's inputs, then what the document declares.
     */
    const litryn_value_row *input = NULL;
    r = used && row && !place->quoted ? own_word(c, row, &out->own) : r;
    r = r == LITRYN_OK && used && !place->quoted && !out->own ? input_at(view, place, &input) : r;
    if (input)
    {
        *out = (litryn_language_word){.row = input, .option = input->property, .input = true};
        return r;
    }
    if (r == LITRYN_OK && !place->called && !out->own && (given || (used && row)))
    {
        r = litryn_language_name_at(view, place, given ? NULL : row, &out->name);
    }
    if (r == LITRYN_OK && !out->command.declared && !out->name && !given)
    {
        out->row = row;
        out->option = c->option.bytes;
    }
    return r;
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
