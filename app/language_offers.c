#include "language_offers.h"
#include "color_value.h"
#include "font_catalogue.h"
#include "library.h"
#include "math_layout.h"
#include "math_parse.h"
#include "publication_compile.h"
#include "publishing.h"
#include "semantic_index.h"
#include <stdio.h>
#include <string.h>

typedef struct offers
{
    const litryn_language_view *view;
    const litryn_language_place *place;
    litryn_language_command command; /* Whose option list the caret stands in. */
    litryn_language_taker taker;
    litryn_language_bytes word; /* What is offered now is written in place of. */
    bool drawn;                 /* The option at the caret is one of what is drawn. */
    bool meant;                 /* What is there is a name, sought by what it may be meant as. */
    litryn_spelling given;      /* The options that other entries give, each ended by a NUL. */
} offers;

static void put(offers *o, litryn_language_offer what)
{
    what.word = o->word;
    o->taker.take(o->taker.user, &what);
}

static litryn_offer_kind kind_of(const char *thing)
{
    static const struct
    {
        const char *thing;
        litryn_offer_kind kind;
    } kinds[] = {{"colour", LITRYN_OFFER_COLOR},    {"gradient", LITRYN_OFFER_COLOR},
                 {"style", LITRYN_OFFER_CLASS},     {"artwork", LITRYN_OFFER_PICTURE},
                 {"outline", LITRYN_OFFER_PICTURE}, {"family", LITRYN_OFFER_VALUE},
                 {"place", LITRYN_OFFER_REFERENCE}, {"page", LITRYN_OFFER_REFERENCE},
                 {"frame", LITRYN_OFFER_REFERENCE}, {"story", LITRYN_OFFER_REFERENCE},
                 {"layer", LITRYN_OFFER_REFERENCE}, {"", LITRYN_OFFER_FUNCTION},
                 {"input", LITRYN_OFFER_VARIABLE}};

    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i)
    {
        if (!strcmp(kinds[i].thing, thing))
        {
            return kinds[i].kind;
        }
    }
    return LITRYN_OFFER_CONSTANT;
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

static litryn_result offer_commands(offers *o)
{
    litryn_command_place standing;
    litryn_language_command in;
    litryn_result r = litryn_language_standing(o->view, o->place, !o->meant, &standing);
    r = r == LITRYN_OK ? litryn_language_inside(o->view, o->place, &in) : r;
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
            put(o, (litryn_language_offer){.name = input->property,
                                           .length = strlen(input->property),
                                           .kind = LITRYN_OFFER_VARIABLE,
                                           .aside = "input"});
        }
    }
    size_t list = 0;
    size_t next = 0;
    for (const litryn_language_name *name;
         (name = litryn_language_each_name(o->view, &list, &next));)
    {
        /* An artwork does not draw itself. */
        if (name->called && (name->stands & standing.stands) && name != in.declared)
        {
            put(o, (litryn_language_offer){.name = name->name,
                                           .length = strlen(name->name),
                                           .kind = name->thing[0] ? kind_of(name->thing)
                                                                  : LITRYN_OFFER_FUNCTION,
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
                (o->meant || strcmp(command->name, "document") != 0 || !has_document(o)))
            {
                put(o, (litryn_language_offer){.name = command->name,
                                               .length = command->length,
                                               .kind = LITRYN_OFFER_FUNCTION,
                                               .means = command->means});
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result read_given(offers *o)
{
    const litryn_language_view *view = o->view;
    litryn_result r = LITRYN_OK;
    for (size_t entry = litryn_language_child(view->syntax, o->place->list);
         r == LITRYN_OK && entry != LITRYN_SYNTAX_NONE;
         entry = litryn_language_after(view->syntax, entry))
    {
        const litryn_language_bytes name = litryn_language_label(view->syntax, entry);
        if (name.length && name.start != o->place->word.start)
        {
            r = litryn_language_spell(view->source, name, &o->given);
            r = r == LITRYN_OK ? litryn_spelling_append(&o->given, "", 1) : r;
        }
    }
    return r;
}

static bool is_given(const offers *o, const char *name)
{
    const char *at = o->given.bytes;
    const char *const end = at + o->given.length;
    while (at != end && strcmp(at, name) != 0)
    {
        at += strlen(at) + 1;
    }
    return at != end;
}

/* `after` follows its name. */
static void offer_option(offers *o, const char *name, const char *after,
                         const litryn_value_row *row)
{
    /* An option that takes nothing there is one to know of, not to write; and one that another
     * entry gives is given. */
    if ((row->kinds || row->names[0]) && !is_given(o, name))
    {
        put(o, (litryn_language_offer){.name = name,
                                       .length = strlen(name),
                                       .after = after,
                                       .kind = LITRYN_OFFER_PROPERTY,
                                       .means = row->means,
                                       .row = row});
    }
}

/* The options of a list, or the parts the record of `option`, whose row is `whole`, has. */
static litryn_result offer_options(offers *o, litryn_language_command command, const char *option,
                                   const litryn_value_row *whole)
{
    const size_t within = strlen(option);
    /* Nothing where its colon is there. */
    const char *after = litryn_language_labelled(o->view->source, o->place->word) ? "" : ": ";
    const litryn_result r = read_given(o);
    litryn_language_options options = {.command = command};
    for (const litryn_value_row *row;
         r == LITRYN_OK && (row = litryn_language_next_option(&options));)
    {
        const char *property = row->property;
        const bool part = !strncmp(property, option, within) && property[within] == '.';
        const char *name = !within ? property : part ? property + within + 1 : "";
        if (name[0] && !strpbrk(name, ".["))
        {
            offer_option(o, name, after, row);
        }
    }
    size_t at = 0;
    for (const litryn_value_row *row;
         r == LITRYN_OK && whole && (row = litryn_value_part_next(whole, &at));)
    {
        offer_option(o, row->property, after, row);
    }
    return r;
}

static void offer_words(offers *o, const litryn_value_row *row)
{
    for (size_t i = 0; i < sizeof(literals) / sizeof(*literals); ++i)
    {
        if (row->kinds & 1u << literals[i].kind)
        {
            put(o, (litryn_language_offer){.name = literals[i].word,
                                           .length = strlen(literals[i].word),
                                           .kind = LITRYN_OFFER_WORD});
        }
    }
    size_t at = 0;
    size_t length = 0;
    for (const char *word;
         strcmp(row->words, "*") && (word = litryn_value_name_next(row->words, &at, &length));)
    {
        put(o, (litryn_language_offer){.name = word, .length = length, .kind = LITRYN_OFFER_WORD});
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
            put(o, (litryn_language_offer){.name = input->property,
                                           .length = strlen(input->property),
                                           .kind = LITRYN_OFFER_VARIABLE,
                                           .aside = "input"});
        }
    }
    /* A style is not built on itself. */
    const litryn_language_view *view = o->view;
    const litryn_language_bytes own =
        litryn_language_value(view->source, view->syntax, &o->place->call, NULL);
    size_t list = 0;
    size_t next = 0;
    for (const litryn_language_name *name; (name = litryn_language_each_name(view, &list, &next));)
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
            put(o, (litryn_language_offer){.before = calls                         ? "\\"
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
    return r;
}

/* The body of the drawing that what the caret is in stands in: its page's or its artwork's, or that
 * of the outermost group round it; LITRYN_SYNTAX_NONE for none. */
static size_t drawing_round(const offers *o)
{
    const litryn_language_call *around = o->place->around.data;
    size_t body = LITRYN_SYNTAX_NONE;
    for (size_t i = o->place->around.length; i-- > 0;)
    {
        const bool group = litryn_language_spells(o->view->source, around[i].name, "group");
        if (!group && !litryn_language_spells(o->view->source, around[i].name, "page") &&
            !litryn_language_spells(o->view->source, around[i].name, "artwork"))
        {
            break;
        }
        body = around[i].body;
        if (!group)
        {
            break;
        }
    }
    return body;
}

/* The object that `call` names, as a line is tied to it: by its name, or by a point of it where
 * that and a dot stand at the caret (`box.right`). */
static litryn_result offer_object(offers *o, const litryn_language_call *call)
{
    const litryn_source *source = o->view->source;
    litryn_language_command command;
    litryn_result r = litryn_language_command_named(o->view, call->name, &command);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool subject = !strcmp(litryn_language_subject(command), "id");
    const litryn_language_bytes id = litryn_language_unquoted(
        source, litryn_language_value(source, o->view->syntax, call, subject ? NULL : "id"));
    if (!id.length || !litryn_language_option_at(command, "id"))
    {
        return LITRYN_OK;
    }
    litryn_spelling written;
    litryn_spelling name;
    litryn_spelling_init(&written, o->view->allocator);
    litryn_spelling_init(&name, o->view->allocator);
    r = litryn_language_spell(source, o->place->word, &written);
    r = r == LITRYN_OK ? litryn_language_spell(source, id, &name) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&name, ".") : r;
    const litryn_value_row *points = litryn_command_option("group", 5, "content-align");
    if (r == LITRYN_OK && !strncmp(written.bytes, name.bytes, name.length))
    {
        const size_t before = name.length;
        size_t at = 0;
        size_t length = 0;
        for (const char *point; r == LITRYN_OK && points &&
                                (point = litryn_value_name_next(points->words, &at, &length));)
        {
            litryn_spelling_cut(&name, before);
            r = litryn_spelling_append(&name, point, length);
            if (r == LITRYN_OK)
            {
                put(o, (litryn_language_offer){.name = name.bytes,
                                               .length = name.length,
                                               .kind = LITRYN_OFFER_REFERENCE,
                                               .aside = "point"});
            }
        }
    }
    else if (r == LITRYN_OK)
    {
        put(o, (litryn_language_offer){.name = name.bytes,
                                       .length = name.length - 1,
                                       .kind = LITRYN_OFFER_REFERENCE,
                                       .aside = "object"});
    }
    litryn_spelling_destroy(&name);
    litryn_spelling_destroy(&written);
    return r;
}

/* The objects that stand with the line whose end the caret is in, however deep in groups. */
static litryn_result offer_objects(offers *o, const litryn_value_row *row)
{
    const size_t body = drawing_round(o);
    if (body == LITRYN_SYNTAX_NONE || o->place->called || o->place->quoted ||
        !litryn_value_row_names(row, "object"))
    {
        return LITRYN_OK;
    }
    litryn_vector waiting; /* litryn_language_calls still to be read. */
    litryn_result r =
        litryn_vector_init(&waiting, o->view->allocator, sizeof(litryn_language_calls),
                           _Alignof(litryn_language_calls));
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_language_calls calls = litryn_language_calls_in(o->view->syntax, body);
    r = litryn_vector_push(&waiting, &calls, sizeof(calls));
    while (r == LITRYN_OK && waiting.length)
    {
        calls = ((const litryn_language_calls *)waiting.data)[--waiting.length];
        for (litryn_language_call call; r == LITRYN_OK && litryn_language_next_call(&calls, &call);)
        {
            r = call.node == o->place->call.node ? LITRYN_OK : offer_object(o, &call);
            if (r == LITRYN_OK && call.body != LITRYN_SYNTAX_NONE &&
                litryn_language_spells(o->view->source, call.name, "group"))
            {
                const litryn_language_calls in =
                    litryn_language_calls_in(o->view->syntax, call.body);
                r = litryn_vector_push(&waiting, &in, sizeof(in));
            }
        }
    }
    litryn_vector_destroy(&waiting);
    return r;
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
        put(o, (litryn_language_offer){
                   .name = colour, .length = strlen(colour), .kind = LITRYN_OFFER_COLOR});
    }
    const litryn_built_in_command *command;
    for (size_t i = 0; !o->place->quoted && (command = litryn_command_at(i)); ++i)
    {
        if (litryn_value_row_calls(row, command))
        {
            put(o, (litryn_language_offer){.before = slash,
                                           .name = command->name,
                                           .length = command->length,
                                           .kind = LITRYN_OFFER_FUNCTION,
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
            put(o, (litryn_language_offer){.before = slash,
                                           .name = name + 1,
                                           .length = length - 1,
                                           .kind = LITRYN_OFFER_FUNCTION});
        }
    }
}

static void offer_family(offers *o, const char *family)
{
    const char *quote = o->place->quoted ? NULL : "\"";
    litryn_language_search search = {0};
    for (const litryn_language_name *own;
         (own = litryn_language_next_named(o->view, family, &search));)
    {
        if (!strcmp(own->thing, "family"))
        {
            return; /* It was offered as the document's. */
        }
    }
    put(o, (litryn_language_offer){.before = quote,
                                   .name = family,
                                   .length = strlen(family),
                                   .after = quote,
                                   .kind = LITRYN_OFFER_VALUE});
}

/* The families that come with the release, for text or for maths: the one that is taken when none
 * is named, then the catalogue's. */
static void offer_families(offers *o, const litryn_value_row *row)
{
    const bool maths = !strcmp(row->property, "math-font");
    if (o->place->called || !litryn_value_row_names(row, "family"))
    {
        return;
    }
    offer_family(o, maths ? LITRYN_MATH_RELEASE_FAMILY : LITRYN_PUBLICATION_BASELINE_FAMILY);
    for (size_t i = 0; i < litryn_font_catalogue_family_count(); ++i)
    {
        const litryn_font_catalogue_family *family = litryn_font_catalogue_family_at(i);
        if ((family->kind == LITRYN_FONT_CATALOGUE_MATHS) == maths)
        {
            offer_family(o, family->name);
        }
    }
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
    o->word = (litryn_language_bytes){start + within, o->place->word.length - within};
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
            put(o, (litryn_language_offer){.name = name,
                                           .length = length,
                                           .kind = in ? LITRYN_OFFER_FOLDER : LITRYN_OFFER_FILE});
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
    r = r == LITRYN_OK ? offer_objects(o, row) : r;
    if (r == LITRYN_OK && !o->place->called && !o->place->quoted && !o->place->reckoned)
    {
        offer_words(o, row);
    }
    offer_known(o, row);
    offer_families(o, row);
    r = r == LITRYN_OK ? offer_files(o, row, at) : r;
    o->word = o->place->word;
    return r;
}

/* What an input can be declared as: its type, or one of some words. */
static void offer_types(offers *o)
{
    unsigned next = 0;
    for (const char *type; !o->place->called && (type = litryn_language_next_type(&next));)
    {
        put(o, (litryn_language_offer){
                   .name = type, .length = strlen(type), .kind = LITRYN_OFFER_WORD});
    }
    const litryn_built_in_command *command;
    for (size_t i = 0; (command = litryn_command_at(i)); ++i)
    {
        if (command->stands & LITRYN_STANDS_CHOICE)
        {
            put(o, (litryn_language_offer){.before = o->place->called ? NULL : "\\",
                                           .name = command->name,
                                           .length = command->length,
                                           .kind = LITRYN_OFFER_FUNCTION,
                                           .means = command->means});
        }
    }
}

/* In an option list or a value in it. */
static litryn_result offer_in_list(offers *o, size_t at, litryn_language_sought sought)
{
    const bool values = sought != LITRYN_SOUGHT_OPTIONS;
    const litryn_language_place *place = o->place;
    const litryn_language_command command = o->command;
    const char *option = place->option.bytes;
    litryn_result r = LITRYN_OK;
    const litryn_value_row *row = option[0] ? litryn_language_value_at(command, option) : NULL;
    o->drawn = command.built_in   ? command.built_in->stands & (unsigned)LITRYN_HOLDS_OBJECTS
               : command.declared ? command.declared->stands & (unsigned)LITRYN_HOLDS_OBJECTS
                                  : false;
    if (values && litryn_language_typed(command, option))
    {
        offer_types(o);
    }
    if (place->spot == LITRYN_LANGUAGE_VALUE)
    {
        return row && values ? offer_value(o, row, at) : LITRYN_OK;
    }
    const char *subject = values && place->first ? litryn_language_subject(command) : "";
    if (subject[0])
    {
        r = offer_value(o, litryn_language_option_at(command, subject), at);
    }
    if (r == LITRYN_OK && sought != LITRYN_SOUGHT_VALUES)
    {
        r = offer_options(o, command, option, row);
    }
    return r == LITRYN_OK && row && values && place->grouped ? offer_value(o, row, at) : r;
}

litryn_result litryn_language_offers(const litryn_language_caret *c, litryn_language_sought sought,
                                     litryn_language_taker taker)
{
    offers o = {.view = &c->view,
                .place = &c->place,
                .command = c->command,
                .meant = sought != LITRYN_SOUGHT_ANY,
                .taker = taker,
                .word = c->place.word};
    litryn_spelling_init(&o.given, c->view.allocator);
    litryn_result r = LITRYN_OK;
    if (c->place.spot == LITRYN_LANGUAGE_COMMAND)
    {
        r = offer_commands(&o);
    }
    else if (c->place.spot != LITRYN_LANGUAGE_NOWHERE)
    {
        r = offer_in_list(&o, c->at, sought);
    }
    litryn_spelling_destroy(&o.given);
    return r;
}

/* What a name may be meant to be: anything that is written as it is. */
static void take_close(void *user, const litryn_language_offer *offer)
{
    if (!offer->before || !offer->before[0])
    {
        litryn_close_name_offer(user, offer->name, offer->length);
    }
}

/* Every command there is: one that may not stand in its place says so once its name is right. */
static void offer_every_command(const litryn_language_view *view, litryn_close_name *search)
{
    const litryn_built_in_command *command;
    for (size_t i = 0; (command = litryn_command_at(i)); ++i)
    {
        litryn_close_name_offer(search, command->name, command->length);
    }
    size_t list = 0;
    size_t next = 0;
    for (const litryn_language_name *name; (name = litryn_language_each_name(view, &list, &next));)
    {
        if (name->called)
        {
            litryn_close_name_offer(search, name->name, strlen(name->name));
        }
    }
}

/* Whether the word at the caret names nothing that can stand there. */
static litryn_result names_nothing(const litryn_language_caret *c, bool *out)
{
    litryn_language_word word;
    const litryn_result r = litryn_language_caret_word(c, &word);
    *out = r == LITRYN_OK && c->place.word.length &&
           (c->labelled ? !word.row
                        : !word.command.built_in && !word.command.declared && !word.name &&
                              !word.input && !word.own);
    return r;
}

/* The search for `m->word`, spelled. */
static litryn_result begin(const litryn_language_view *view, litryn_language_meant *m)
{
    const litryn_result r = litryn_language_spell(view->source, m->word, &m->written);
    return r == LITRYN_OK
               ? litryn_close_name_start(&m->search, view->allocator,
                                         (const unsigned char *)m->written.bytes, m->written.length)
               : r;
}

static litryn_result among_offers(const litryn_language_caret *c, litryn_language_meant *m)
{
    bool nothing = false;
    size_t count = 0;
    litryn_result r = names_nothing(c, &nothing);
    if (r != LITRYN_OK || !nothing)
    {
        return r;
    }
    m->word = c->place.word;
    m->called = c->place.called;
    r = begin(&c->view, m);
    r = r == LITRYN_OK
            ? litryn_language_offers(c, c->labelled ? LITRYN_SOUGHT_OPTIONS : LITRYN_SOUGHT_VALUES,
                                     (litryn_language_taker){&m->search, take_close})
            : r;
    (void)litryn_close_name_found(&m->search, &count);
    if (r == LITRYN_OK && !count && c->place.spot == LITRYN_LANGUAGE_COMMAND)
    {
        offer_every_command(&c->view, &m->search);
    }
    return r;
}

/* The letters of a maths name after the backslash at `start`. */
static litryn_language_bytes maths_name(const litryn_source *source, size_t start)
{
    const size_t length = litryn_source_length(source);
    size_t end = start + 1;
    unsigned char byte = 'a';
    while (end < length &&
           litryn_source_copy(source, litryn_source_revision(source), end, 1, &byte) == LITRYN_OK &&
           ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')))
    {
        ++end;
    }
    return (litryn_language_bytes){start + 1, end - start - 1};
}

/* Where the id begins that the reference at `start` is to, `\\ref(id)` or `\\link(id){…}`, or
 * `start` for a call that is neither. */
static size_t target_start(const litryn_language_view *view, size_t start)
{
    litryn_language_call call;
    const litryn_language_bytes target =
        litryn_language_call_from(view->syntax, start, &call)
            ? litryn_language_value(view->source, view->syntax, &call, NULL)
            : (litryn_language_bytes){0};
    return target.length ? target.start : start;
}

litryn_result litryn_language_meant_at(const litryn_language_view *asked, unsigned code,
                                       size_t start, litryn_language_meant *out)
{
    litryn_language_caret caret;
    litryn_language_view view = *asked;
    /* A folder is not read for this. */
    view.host.list = NULL;
    *out = (litryn_language_meant){0};
    litryn_spelling_init(&out->written, view.allocator);
    (void)litryn_close_name_start(&out->search, view.allocator, NULL, 0);
    litryn_result r = LITRYN_OK;
    if (start >= litryn_source_length(view.source))
    {
        return r;
    }
    if (code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MATH_NAME)
    {
        out->word = maths_name(view.source, start);
        out->called = true;
        r = begin(&view, out);
        litryn_math_offer_names(&out->search);
    }
    else
    {
        /* In the name that begins there, after its backslash or its quote if it has one. */
        start = code == 2000 + LITRYN_SEMANTIC_MISSING_TARGET ? target_start(&view, start) : start;
        r = litryn_language_caret_at(&view, start + 1, &caret);
        if (r == LITRYN_OK)
        {
            r = among_offers(&caret, out);
            litryn_language_caret_release(&caret);
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_language_meant_release(out);
    }
    return r;
}

void litryn_language_meant_release(litryn_language_meant *m)
{
    litryn_close_name_finish(&m->search);
    litryn_spelling_destroy(&m->written);
}
