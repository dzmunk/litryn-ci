#include "color_value.h"
#include "font_catalogue.h"
#include "language_meaning.h"
#include "library.h"
#include "math_layout.h"
#include "publication_compile.h"
#include <stdio.h>
#include <string.h>

/* What can be written at the caret: after a backslash the commands that may stand there, in an
 * option list the options its command takes and has not been given, and as an option's value the
 * words, the names and the commands it takes. */

/* The protocol's kinds of what is offered. */
enum
{
    KIND_FUNCTION = 3,
    KIND_VARIABLE = 6,
    KIND_CLASS = 7,
    KIND_PROPERTY = 10,
    KIND_VALUE = 12,
    KIND_COLOR = 16,
    KIND_FILE = 17,
    KIND_REFERENCE = 18,
    KIND_FOLDER = 19,
    KIND_WORD = 20,
    KIND_CONSTANT = 21,
    KIND_PICTURE = 22
};

typedef struct offers
{
    const litryn_language_view *view;
    const litryn_language_place *place;
    litryn_json_writer *w;
    litryn_vector edit; /* The part of an offer's edit that is the same for all. */
    size_t count;
    bool drawn; /* The option at the caret is one of what is drawn. */
} offers;

/* One offer: `before`, `name` and `after` are written in place of the word at the caret. */
typedef struct offer
{
    const char *before, *name, *after;
    size_t length; /* The name's. */
    unsigned kind;
    const char *aside;           /* What it is, in a word, */
    const char *means;           /* what it does, in the words of the language's tables, */
    const char *says;            /* and what a name stands for. NULL or "" for none. */
    const litryn_value_row *row; /* What there is to know of an option; NULL for any other. */
} offer;

static void put(offers *o, offer what)
{
    litryn_json_writer *w = o->w;
    /* A command's name has its backslash, in the label too, where none is written yet. */
    const char *slash = what.before && what.before[0] == '\\' ? what.before : "";
    (void)litryn_json_put(w, "%s{\"label\":\"", o->count ? "," : "");
    (void)litryn_json_part(w, slash, strlen(slash));
    (void)litryn_json_part(w, what.name, what.length);
    (void)litryn_json_put(w, "\",\"kind\":%u,\"sortText\":\"%06zu\"", what.kind, o->count++);
    if (what.aside && what.aside[0] && o->view->client.described)
    {
        (void)litryn_json_put(w, ",\"labelDetails\":{\"description\":\"%s\"}", what.aside);
    }
    /* An input of a declared command has no line. */
    const bool lined = what.means && what.means[0];
    if (lined || (what.says && what.says[0]))
    {
        (void)litryn_json_put(w, ",\"detail\":\"");
        lined ? litryn_language_put_text(w, what.means, strlen(what.means), false)
              : (void)litryn_json_part(w, what.says, strlen(what.says));
        (void)litryn_json_put(w, "\"");
    }
    if (what.row)
    {
        const bool marked = o->view->client.marked_offer;
        (void)litryn_json_put(w, ",\"documentation\":{\"kind\":\"%s\",\"value\":\"",
                              marked ? "markdown" : "plaintext");
        litryn_language_put_row(w, what.row, marked);
        (void)litryn_json_put(w, "\"}");
    }
    (void)litryn_json_bytes(w, o->edit.data, o->edit.length);
    (void)litryn_json_part(w, what.before, what.before ? strlen(what.before) : 0);
    (void)litryn_json_part(w, what.name, what.length);
    (void)litryn_json_part(w, what.after, what.after ? strlen(what.after) : 0);
    (void)litryn_json_put(w, "\"}}");
}

/* What an offer's edit begins with: the bytes of `word`, and before `at` for a client that can tell
 * the two apart. */
static litryn_result begin_edit(offers *o, litryn_language_bytes word, size_t at)
{
    const litryn_language_view *view = o->view;
    litryn_json_writer w = {.out = &o->edit, .limit = SIZE_MAX, .status = LITRYN_OK};
    const size_t end = word.start + word.length;
    litryn_vector_clear(&o->edit);
    litryn_result r =
        litryn_json_put(&w, ",\"textEdit\":{\"%s\":", view->client.replaces ? "insert" : "range");
    if (r == LITRYN_OK && view->client.replaces)
    {
        r = litryn_language_put_range(view, &w, word.start, at);
        (void)litryn_json_put(&w, ",\"replace\":");
    }
    r = r == LITRYN_OK ? litryn_language_put_range(view, &w, word.start, end) : r;
    (void)litryn_json_put(&w, ",\"newText\":\"");
    return r == LITRYN_OK ? w.status : r;
}

/* The next name of the document's lists, each spelling of a thing once: one that a list before its
 * own has too is passed over. Both count from zero: the lists, and the names in one. */
static const litryn_language_name *next_name(const litryn_language_view *view, size_t *list,
                                             size_t *at)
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

static unsigned kind_of(const char *thing)
{
    static const struct
    {
        const char *thing;
        unsigned kind;
    } kinds[] = {{"colour", KIND_COLOR},    {"gradient", KIND_COLOR},  {"style", KIND_CLASS},
                 {"artwork", KIND_PICTURE}, {"outline", KIND_PICTURE}, {"family", KIND_VALUE},
                 {"place", KIND_REFERENCE}, {"page", KIND_REFERENCE},  {"frame", KIND_REFERENCE},
                 {"story", KIND_REFERENCE}, {"layer", KIND_REFERENCE}, {"", KIND_FUNCTION},
                 {"input", KIND_VARIABLE}};

    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i)
    {
        if (!strcmp(kinds[i].thing, thing))
        {
            return kinds[i].kind;
        }
    }
    return KIND_CONSTANT;
}

/* What is written as a word and is none (litryn_value_row.words). */
static const struct
{
    litryn_value_kind kind;
    const char *word;
} literals[] = {{LITRYN_VALUE_BOOLEAN, "true"},
                {LITRYN_VALUE_BOOLEAN, "false"},
                {LITRYN_VALUE_NONE, "none"}};

static bool takes_word(const litryn_value_row *row, const char *word, size_t length)
{
    for (size_t i = 0; i < sizeof(literals) / sizeof(*literals); ++i)
    {
        if ((row->kinds & 1u << literals[i].kind) && strlen(literals[i].word) == length &&
            !memcmp(literals[i].word, word, length))
        {
            return true;
        }
    }
    size_t at = 0;
    size_t n = 0;
    for (const char *own; (own = litryn_value_name_next(row->words, &at, &n));)
    {
        if (n == length && !memcmp(own, word, n))
        {
            return true;
        }
    }
    return false;
}

/* Whether the value of `row` can be the name of this input of the artwork or the command it is
 * written in. What is drawn reads there an input of words, or of `true` and `false`, as the word it
 * is given. */
static bool input_fits(const offers *o, const litryn_value_row *row, const litryn_value_row *input)
{
    char thing[16];
    size_t at = 0;
    size_t length = 0;
    bool fits = litryn_value_row_names(row, "input");
    for (const char *name; !fits && (name = litryn_value_name_next(input->names, &at, &length));)
    {
        (void)snprintf(thing, sizeof(thing), "%.*s", (int)length, name);
        fits = litryn_language_takes(o->place, row, thing, input->kinds);
    }
    if (fits || !o->drawn || input->names[0])
    {
        return fits;
    }
    at = 0;
    for (const char *word; !fits && (word = litryn_value_name_next(input->words, &at, &length));)
    {
        fits = takes_word(row, word, length);
    }
    const bool any = !input->words[0] && (input->kinds & 1u << LITRYN_VALUE_SYMBOL);
    return fits || (any && row->words[0]) ||
           (row->kinds & input->kinds & 1u << LITRYN_VALUE_BOOLEAN);
}

/* Whether the file has a `\\document`, but for the call whose name the caret is in. */
static bool has_document(const offers *o)
{
    const litryn_language_view *view = o->view;
    litryn_language_calls calls =
        litryn_language_calls_in(view->syntax, litryn_syntax_tree_root(view->syntax));
    litryn_language_call call;
    while (litryn_language_next_call(&calls, &call))
    {
        if (call.name.start != o->place->word.start &&
            litryn_language_spells(view->source, call.name, "document"))
        {
            return true;
        }
    }
    return false;
}

static litryn_result offer_commands(offers *o, size_t at)
{
    litryn_command_place standing;
    litryn_language_command in;
    litryn_result r = litryn_language_standing(o->view, o->place, &standing);
    r = r == LITRYN_OK ? litryn_language_inside(o->view, o->place, &in) : r;
    r = r == LITRYN_OK ? begin_edit(o, o->place->word, at) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The document's own first. */
    for (size_t i = 0; in.declared && i < in.declared->input_count; ++i)
    {
        const litryn_value_row *input = litryn_language_inputs(in.names, in.declared) + i;
        const unsigned shown = 1u << LITRYN_VALUE_STRING | 1u << LITRYN_VALUE_INTEGER;
        if ((input->kinds & shown) && (standing.stands & LITRYN_STANDS_INLINE))
        {
            put(o, (offer){.name = input->property,
                           .length = strlen(input->property),
                           .kind = KIND_VARIABLE,
                           .aside = "input"});
        }
    }
    size_t list = 0;
    size_t next = 0;
    for (const litryn_language_name *name; (name = next_name(o->view, &list, &next));)
    {
        /* An artwork does not draw itself. */
        if (name->called && (name->stands & standing.stands) && name != in.declared)
        {
            put(o, (offer){.name = name->name,
                           .length = strlen(name->name),
                           .kind = name->thing[0] ? kind_of(name->thing) : KIND_FUNCTION,
                           .aside = litryn_language_said(name),
                           .says = name->says});
        }
    }
    /* In a text, what is made of text before the pictures and pages that may stand in it too. */
    const bool text = (standing.stands & LITRYN_STANDS_INLINE) != 0;
    for (unsigned turn = 0; turn < 2; ++turn)
    {
        const litryn_built_in_command *command;
        for (size_t i = 0; (command = litryn_command_at(i)); ++i)
        {
            const bool later = text && (command->stands & (unsigned)LITRYN_HOLDS_PAGES);
            if ((command->stands & standing.stands) && later == (turn == 1) &&
                (strcmp(command->name, "document") != 0 || !has_document(o)))
            {
                put(o, (offer){.name = command->name,
                               .length = command->length,
                               .kind = KIND_FUNCTION,
                               .means = command->means});
            }
        }
    }
    return o->w->status;
}

/* What follows an option's name that is written at the caret: nothing where its colon is there. */
static const char *after_option(const offers *o)
{
    return litryn_language_labelled(o->view->source, o->place->word) ? "" : ": ";
}

static void offer_option(offers *o, const char *name, const litryn_value_row *row)
{
    /* An option that takes nothing there is one to know of, not to write; and one that another
     * entry gives is given. */
    if ((row->kinds || row->names[0]) &&
        litryn_language_entry(o->view->source, o->view->syntax, o->place->list, name,
                              o->place->word.start) == LITRYN_SYNTAX_NONE)
    {
        put(o, (offer){.name = name,
                       .length = strlen(name),
                       .after = after_option(o),
                       .kind = KIND_PROPERTY,
                       .means = row->means,
                       .row = row});
    }
}

/* The options of a list, or the parts the record of `option`, whose row is `whole`, has. */
static void offer_options(offers *o, litryn_language_command command, const char *option,
                          const litryn_value_row *whole)
{
    const size_t within = strlen(option);
    litryn_language_options options = {.command = command};
    for (const litryn_value_row *row; (row = litryn_language_next_option(&options));)
    {
        const char *property = row->property;
        const bool part = !strncmp(property, option, within) && property[within] == '.';
        const char *name = !within ? property : part ? property + within + 1 : "";
        if (name[0] && !strpbrk(name, ".["))
        {
            offer_option(o, name, row);
        }
    }
    size_t at = 0;
    for (const litryn_value_row *row; whole && (row = litryn_value_part_next(whole, &at));)
    {
        offer_option(o, row->property, row);
    }
}

static void offer_words(offers *o, const litryn_value_row *row)
{
    for (size_t i = 0; i < sizeof(literals) / sizeof(*literals); ++i)
    {
        if (row->kinds & 1u << literals[i].kind)
        {
            put(o, (offer){.name = literals[i].word,
                           .length = strlen(literals[i].word),
                           .kind = KIND_WORD});
        }
    }
    size_t at = 0;
    size_t length = 0;
    for (const char *word;
         strcmp(row->words, "*") && (word = litryn_value_name_next(row->words, &at, &length));)
    {
        put(o, (offer){.name = word, .length = length, .kind = KIND_WORD});
    }
}

/* The document's names, and its commands with a backslash, that the value of `row` can be. */
static litryn_result offer_names(offers *o, const litryn_value_row *row)
{
    const bool called = o->place->called;
    litryn_language_command in;
    const litryn_result r = litryn_language_inside(o->view, o->place, &in);
    for (size_t i = 0; r == LITRYN_OK && !called && in.declared && i < in.declared->input_count;
         ++i)
    {
        const litryn_value_row *input = litryn_language_inputs(in.names, in.declared) + i;
        if (input_fits(o, row, input))
        {
            put(o, (offer){.name = input->property,
                           .length = strlen(input->property),
                           .kind = KIND_VARIABLE,
                           .aside = "input"});
        }
    }
    /* A style is not built on itself. */
    const litryn_language_view *view = o->view;
    const litryn_language_bytes own =
        litryn_language_value(view->source, view->syntax, &o->place->call, NULL);
    size_t list = 0;
    size_t next = 0;
    for (const litryn_language_name *name; (name = next_name(view, &list, &next));)
    {
        if (!strcmp(row->property, "base") && own.length &&
            litryn_language_spells(view->source, own, name->name))
        {
            continue;
        }
        const bool quoted = !strcmp(name->thing, "family");
        const bool artwork = !strcmp(name->thing, "artwork");
        const bool stands =
            called ? name->called && (!name->named || artwork) : quoted || !o->place->quoted;
        if (stands && litryn_language_takes(o->place, row, name->thing, name->kinds))
        {
            const bool calls = !called && !name->named;
            put(o, (offer){.before = calls                         ? "\\"
                                     : quoted && !o->place->quoted ? "\""
                                                                   : NULL,
                           .name = name->name,
                           .length = strlen(name->name),
                           .after = quoted && !o->place->quoted ? "\"" : NULL,
                           .kind = kind_of(name->thing),
                           .aside = litryn_language_said(name),
                           .says = name->says});
        }
    }
    return r == LITRYN_OK ? o->w->status : r;
}

/* The colours and commands of the language that the value of `row` can be. */
static void offer_known(offers *o, const litryn_value_row *row)
{
    const bool called = o->place->called;
    const char *slash = called ? NULL : "\\";
    const char *colour;
    for (size_t i = 0; !called && !o->place->quoted && litryn_value_row_names(row, "colour") &&
                       (colour = litryn_color_release_name(i));
         ++i)
    {
        put(o, (offer){.name = colour, .length = strlen(colour), .kind = KIND_COLOR});
    }
    const litryn_built_in_command *command;
    for (size_t i = 0; !o->place->quoted && (command = litryn_command_at(i)); ++i)
    {
        if (litryn_value_row_calls(row, command))
        {
            put(o, (offer){.before = slash,
                           .name = command->name,
                           .length = command->length,
                           .kind = KIND_FUNCTION,
                           .means = command->means});
        }
    }
    /* What is written as a command there alone: `for: \\header`. */
    size_t at = 0;
    size_t length = 0;
    for (const char *name; (name = litryn_value_name_next(row->names, &at, &length));)
    {
        if (name[0] == '\\' && !o->place->quoted &&
            !litryn_command_find((const unsigned char *)name + 1, length - 1))
        {
            put(o, (offer){.before = slash,
                           .name = name + 1,
                           .length = length - 1,
                           .kind = KIND_FUNCTION});
        }
    }
}

static litryn_result offer_family(offers *o, const char *family)
{
    const char *quote = o->place->quoted ? NULL : "\"";
    litryn_language_search search = {0};
    for (const litryn_language_name *own;
         (own = litryn_language_next_named(o->view, family, &search));)
    {
        if (!strcmp(own->thing, "family"))
        {
            return LITRYN_OK; /* It was offered as the document's. */
        }
    }
    put(o, (offer){.before = quote,
                   .name = family,
                   .length = strlen(family),
                   .after = quote,
                   .kind = KIND_VALUE});
    return o->w->status;
}

/* The families that come with the release, for text or for maths: the one that is taken when none
 * is named, then the catalogue's. */
static litryn_result offer_families(offers *o, const litryn_value_row *row)
{
    const bool maths = !strcmp(row->property, "math-font");
    if (o->place->called || !litryn_value_row_names(row, "family"))
    {
        return LITRYN_OK;
    }
    litryn_result r =
        offer_family(o, maths ? LITRYN_MATH_RELEASE_FAMILY : LITRYN_PUBLICATION_BASELINE_FAMILY);
    for (size_t i = 0; r == LITRYN_OK && i < litryn_font_catalogue_family_count(); ++i)
    {
        const litryn_font_catalogue_family *family = litryn_font_catalogue_family_at(i);
        r = (family->kind == LITRYN_FONT_CATALOGUE_MATHS) == maths ? offer_family(o, family->name)
                                                                   : r;
    }
    return r;
}

/* The files of the folder that is written at the caret so far, and the folders in it. */
static litryn_result offer_files(offers *o, const litryn_value_row *row, size_t at)
{
    static const struct
    {
        const char *thing;
        bool (*valid)(const unsigned char *path, size_t length);
    } files[] = {{"image file", litryn_resource_path_valid},
                 {"font file", litryn_font_path_valid},
                 {"library file", litryn_library_path_valid},
                 {"chapter file", litryn_library_path_valid},
                 {"profile file", litryn_profile_path_valid}};

    const litryn_language_view *view = o->view;
    size_t k = 0;
    while (k < sizeof(files) / sizeof(*files) && !litryn_value_row_names(row, files[k].thing))
    {
        ++k;
    }
    if (k == sizeof(files) / sizeof(*files) || !view->host.list || !o->place->quoted)
    {
        return LITRYN_OK;
    }
    litryn_spelling folder;
    litryn_vector names = {0};
    char *bytes = NULL;
    const size_t start = o->place->word.start;
    litryn_spelling_init(&folder, view->allocator);
    litryn_result r = litryn_spelling_extend(&folder, at - start, &bytes);
    r = r == LITRYN_OK && at > start
            ? litryn_source_copy(view->source, litryn_source_revision(view->source), start,
                                 at - start, bytes)
            : r;
    const char *slash = r == LITRYN_OK ? strrchr(folder.bytes, '/') : NULL;
    const size_t within = slash ? (size_t)(slash - folder.bytes) + 1 : 0;
    litryn_spelling_cut(&folder, within);
    r = r == LITRYN_OK ? litryn_vector_init(&names, view->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? view->host.list(view->host.user, folder.bytes, &names) : r;
    r = r == LITRYN_OK
            ? begin_edit(o, (litryn_language_bytes){start + within, o->place->word.length - within},
                         at)
            : r;
    const char *name = names.data;
    for (const char *end = name + names.length; r == LITRYN_OK && name != end;
         name += strlen(name) + 1)
    {
        const size_t length = strlen(name);
        const bool in = length && name[length - 1] == '/';
        litryn_spelling_cut(&folder, within);
        r = litryn_spelling_add(&folder, name);
        if (r == LITRYN_OK &&
            (in || files[k].valid((const unsigned char *)folder.bytes, folder.length)))
        {
            put(o, (offer){.name = name, .length = length, .kind = in ? KIND_FOLDER : KIND_FILE});
        }
    }
    litryn_vector_destroy(&names);
    litryn_spelling_destroy(&folder);
    return r;
}

/* What the value of `row` can be, the caret standing in it: the document's own before the words
 * and names it shares with every other. */
static litryn_result offer_value(offers *o, const litryn_value_row *row, size_t at)
{
    litryn_result r = offer_names(o, row);
    if (r == LITRYN_OK && !o->place->called && !o->place->quoted && !o->place->reckoned)
    {
        offer_words(o, row);
    }
    offer_known(o, row);
    r = r == LITRYN_OK ? offer_families(o, row) : r;
    return r == LITRYN_OK ? offer_files(o, row, at) : r;
}

/* What an input can be declared as: its type, or one of some words. */
static void offer_types(offers *o)
{
    for (unsigned kind = 0; !o->place->called && kind <= LITRYN_PUBLISHING_INPUT_GEOMETRY; ++kind)
    {
        if (kind != LITRYN_PUBLISHING_INPUT_CHOICE)
        {
            const char *type = litryn_publishing_input_type((unsigned char)kind);
            put(o, (offer){.name = type, .length = strlen(type), .kind = KIND_WORD});
        }
    }
    const litryn_built_in_command *command;
    for (size_t i = 0; (command = litryn_command_at(i)); ++i)
    {
        if (command->stands & LITRYN_STANDS_CHOICE)
        {
            put(o, (offer){.before = o->place->called ? NULL : "\\",
                           .name = command->name,
                           .length = command->length,
                           .kind = KIND_FUNCTION,
                           .means = command->means});
        }
    }
}

/* In an option list or a value in it. */
static litryn_result offer_in_list(offers *o, size_t at)
{
    const litryn_language_place *place = o->place;
    const char *option = place->option.bytes;
    litryn_language_command command;
    litryn_result r = litryn_language_command_at(o->view, place, &command);
    r = r == LITRYN_OK ? begin_edit(o, place->word, at) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_value_row *row = option[0] ? litryn_language_value_at(command, option) : NULL;
    o->drawn = command.built_in   ? command.built_in->stands & (unsigned)LITRYN_HOLDS_OBJECTS
               : command.declared ? command.declared->stands & (unsigned)LITRYN_HOLDS_OBJECTS
                                  : false;
    const char *input = strchr(option, '.');
    if (command.built_in && input && !strchr(input + 1, '.') &&
        !strncmp(option, "inputs", (size_t)(input - option)))
    {
        offer_types(o);
    }
    if (place->spot == LITRYN_LANGUAGE_VALUE)
    {
        return row ? offer_value(o, row, at) : LITRYN_OK;
    }
    const char *subject = litryn_language_subject(command);
    if (place->first && subject[0])
    {
        r = offer_value(o, litryn_language_option_at(command, subject), at);
        r = r == LITRYN_OK ? begin_edit(o, place->word, at) : r;
    }
    offer_options(o, command, option, row);
    return r == LITRYN_OK && row && place->grouped ? offer_value(o, row, at) : r;
}

litryn_result litryn_language_complete(const litryn_language_view *view, const litryn_json *json,
                                       size_t params, litryn_json_writer *w)
{
    size_t at = 0;
    litryn_language_place place;
    litryn_result r = litryn_language_position(view, json, params, &at);
    r = r == LITRYN_OK
            ? litryn_language_place_at(view->allocator, view->source, view->syntax, at, &place)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_language_view known;
    offers o = {.view = &known, .place = &place, .w = w};
    const bool asked = place.spot != LITRYN_LANGUAGE_NOWHERE;
    (void)litryn_json_put(w, "{\"isIncomplete\":false,\"items\":[");
    r = litryn_vector_init(&o.edit, view->allocator, 1, 1);
    r = r == LITRYN_OK && asked ? litryn_language_with_names(view, &known) : r;
    if (r == LITRYN_OK && asked)
    {
        r = place.spot == LITRYN_LANGUAGE_COMMAND ? offer_commands(&o, at) : offer_in_list(&o, at);
    }
    (void)litryn_json_put(w, "]}");
    litryn_vector_destroy(&o.edit);
    litryn_language_place_release(&place);
    return r == LITRYN_OK ? w->status : r;
}
