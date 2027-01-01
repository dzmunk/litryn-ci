#include "language_names.h"
#include "language_syntax.h"
#include "library.h"
#include "semantic_index.h"
#include <stdlib.h>
#include <string.h>

#define KIND(kind) (1u << LITRYN_VALUE_##kind)

/* What an input declared with each type name takes, as an option's row says it. */
static const struct input_type
{
    const char *name, *expected, *names;
    unsigned kinds;
} input_types[] = {
    {"length", "a length", "number", KIND(LENGTH) | KIND(EM)},
    {"percentage", "a percentage", "number", KIND(RATIO)},
    {"angle", "an angle", "number", KIND(ANGLE)},
    {"number", "a number", "number", KIND(INTEGER) | KIND(FRACTION)},
    {"integer", "a whole number", "number", KIND(INTEGER)},
    {"string", "a text in quotes", "string", KIND(STRING)},
    {"boolean", "true or false", "", KIND(BOOLEAN)},
    {"symbol", "a word", "", KIND(SYMBOL)},
    {"color", "a colour", "colour", KIND(SYMBOL) | KIND(COLOR) | KIND(RECORD)},
    {"paint", "a colour or a gradient", "colour, gradient",
     KIND(SYMBOL) | KIND(COLOR) | KIND(RECORD)},
    {"geometry", "an outline", "outline", KIND(GEOMETRY)},
    {"list", "a list", "list", KIND(LIST)},
    {"choice", "", "", KIND(SYMBOL)},
};

/* What is read, and the names found so far. */
typedef struct maker
{
    litryn_language_names *names;
    litryn_spelling spelled; /* A name being put together. */
    /* An input's `\\choice` as its row says it: every entry, the words among them, and the first,
     * held, which is its default; NULL for an input that is none. */
    litryn_spelling choice, words;
    const char *first;
    /* The text the origins read now are of. */
    const litryn_source *source;
    litryn_source_id source_id;
    const litryn_authored_result *authored;
} maker;

static void maker_init(maker *m, litryn_allocator allocator)
{
    litryn_spelling_init(&m->spelled, allocator);
    litryn_spelling_init(&m->choice, allocator);
    litryn_spelling_init(&m->words, allocator);
}

static void maker_destroy(maker *m)
{
    litryn_spelling_destroy(&m->spelled);
    litryn_spelling_destroy(&m->choice);
    litryn_spelling_destroy(&m->words);
}

/* The bytes at `origin`, held; "" for a text that is not at hand. */
static litryn_result hold_written(maker *m, litryn_authored_origin origin, const char **out)
{
    *out = "";
    const litryn_source *of =
        origin.length
            ? litryn_authored_result_origin_source(m->authored, &origin, m->source_id, m->source)
            : NULL;
    char *text = NULL;
    litryn_result r =
        of ? litryn_held_text_make(&m->names->texts, origin.length, &text) : LITRYN_OK;
    if (r == LITRYN_OK && text)
    {
        r = litryn_authored_result_copy_origin(m->authored, &origin, m->source_id, m->source, text);
        *out = text;
    }
    return r;
}

/* Whether a name was written by whoever wrote the document: what is generated begins with a mark no
 * name does. */
static bool written_name(const char *name)
{
    return name && litryn_name_start((unsigned char)name[0], false);
}

static litryn_result add(maker *m, litryn_language_name name)
{
    litryn_result r = litryn_held_text_copy(&m->names->texts, name.name, &name.name);
    name.says = name.says ? name.says : "";
    name.subject = name.subject ? name.subject : "";
    return r == LITRYN_OK ? litryn_vector_push(&m->names->all, &name, sizeof(name)) : r;
}

static litryn_result add_named(maker *m, const char *name, const char *thing, const char *says)
{
    return written_name(name) ? add(m,
                                    (litryn_language_name){
                                        .name = name, .thing = thing, .says = says, .named = true})
                              : LITRYN_OK;
}

static unsigned quantity_kinds(litryn_quantity value)
{
    switch (value.kind)
    {
        case LITRYN_QUANTITY_LENGTH:
            return value.as.length.em.numerator ? KIND(EM) : KIND(LENGTH);
        case LITRYN_QUANTITY_RATIO:
            return KIND(RATIO);
        case LITRYN_QUANTITY_ANGLE:
            return KIND(ANGLE);
        default:
            return value.as.scalar.denominator == 1 ? KIND(INTEGER) : KIND(FRACTION);
    }
}

/* The shared values, or records' parts, `count` of them. */
static litryn_result add_values(maker *m, const litryn_publishing_value *values, size_t count)
{
    static const char *const things[] = {[LITRYN_PUBLISHING_VALUE_QUANTITY] = "number",
                                         [LITRYN_PUBLISHING_VALUE_COLOR] = "colour",
                                         [LITRYN_PUBLISHING_VALUE_GRADIENT] = "gradient",
                                         [LITRYN_PUBLISHING_VALUE_OUTLINE] = "outline",
                                         [LITRYN_PUBLISHING_VALUE_LINE] = "line",
                                         [LITRYN_PUBLISHING_VALUE_STRING] = "string",
                                         [LITRYN_PUBLISHING_VALUE_RECORD] = "record",
                                         [LITRYN_PUBLISHING_VALUE_LIST] = "list"};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_publishing_value *v = values + i;
        if (!written_name(v->id))
        {
            continue;
        }
        /* An outline is drawn by its name written as a command, a string and a number shown. */
        const bool number = v->kind == LITRYN_PUBLISHING_VALUE_QUANTITY;
        const bool drawn = v->kind == LITRYN_PUBLISHING_VALUE_OUTLINE;
        const bool shown = v->kind == LITRYN_PUBLISHING_VALUE_STRING ||
                           (number && v->value.kind == LITRYN_QUANTITY_SCALAR);
        litryn_language_name name = {.name = v->id,
                                     .thing = things[v->kind],
                                     .kinds = number ? quantity_kinds(v->value) : 0,
                                     .named = true,
                                     .called = drawn || shown,
                                     .stands = drawn   ? LITRYN_STANDS_OUTLINE
                                               : shown ? LITRYN_STANDS_INLINE
                                                       : LITRYN_STANDS_NOWHERE};
        r = hold_written(m, v->spelled, &name.says);
        r = r == LITRYN_OK ? add(m, name) : r;
    }
    return r;
}

static const struct input_type *type_named(const char *name)
{
    size_t i = 0;
    while (strcmp(input_types[i].name, name) && i + 1 < sizeof(input_types) / sizeof(*input_types))
    {
        ++i;
    }
    return input_types + i;
}

/* Adds an entry of an input's `\\choice`, as written; none for one whose text is not at hand. */
static litryn_result add_choice(maker *m, const char *entry, size_t length)
{
    if (!length)
    {
        return LITRYN_OK;
    }
    litryn_spelling *const lists[] = {&m->choice, &m->words};
    /* A value written out with a comma in it is none of the words. */
    const size_t count = memchr(entry, ',', length) ? 1 : 2;
    litryn_result r =
        m->first ? LITRYN_OK : litryn_held_text_hold(&m->names->texts, entry, length, &m->first);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_spelling_add(lists[i], lists[i]->length ? ", " : i ? "" : "one of: ");
        r = r == LITRYN_OK ? litryn_spelling_append(lists[i], entry, length) : r;
    }
    return r;
}

/* An input of `of`: its type, its default as written, NULL for none, and what it chooses from, if
 * entries were added since the last. */
static litryn_result add_input(maker *m, const char *of, const char *input, const char *type,
                               const char *written)
{
    const struct input_type *is = type_named(type);
    const char *value = m->first ? m->first : written;
    litryn_value_row row = {.means = "",
                            .expected = is->expected,
                            .names = m->first ? "" : is->names,
                            .kinds = is->kinds,
                            .default_value = {.kind = value ? LITRYN_VALUE_DEFAULT_WRITTEN
                                                            : LITRYN_VALUE_DEFAULT_REQUIRED,
                                              .text = value ? value : "required"}};
    litryn_held_text *texts = &m->names->texts;
    litryn_result r = litryn_held_text_copy(texts, of, &row.context);
    r = r == LITRYN_OK ? litryn_held_text_copy(texts, input, &row.property) : r;
    r = r == LITRYN_OK ? litryn_held_text_copy(texts, m->words.bytes, &row.words) : r;
    r = r == LITRYN_OK && m->first ? litryn_held_text_copy(texts, m->choice.bytes, &row.expected)
                                   : r;
    litryn_spelling_cut(&m->choice, 0);
    litryn_spelling_cut(&m->words, 0);
    m->first = NULL;
    return r == LITRYN_OK ? litryn_vector_push(&m->names->inputs, &row, sizeof(row)) : r;
}

/* Input `k` of the graph, whose entries of a `\\choice` are the next from `*entry` on. */
static litryn_result add_artwork_input(maker *m, const litryn_publishing_view *view, size_t k,
                                       size_t *entry)
{
    const litryn_publishing_input *input = view->inputs + k;
    const char *written = "";
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && *entry < view->choice_count && view->choices[*entry].input <= k;
         ++*entry)
    {
        const bool its = view->choices[*entry].input == k;
        r = its ? hold_written(m, view->choices[*entry].at, &written) : r;
        r = r == LITRYN_OK && its ? add_choice(m, written, strlen(written)) : r;
    }
    r = r == LITRYN_OK ? hold_written(m, input->spelled, &written) : r;
    return r == LITRYN_OK ? add_input(m, view->owners[input->owner].id, input->id,
                                      litryn_publishing_input_type(input->kind),
                                      input->required ? NULL : written)
                          : r;
}

/* The artworks, each with its inputs, which are in the artworks' order. */
static litryn_result add_artworks(maker *m, const litryn_publishing_view *view)
{
    litryn_result r = LITRYN_OK;
    size_t k = 0;
    size_t entry = 0;
    for (size_t i = 0; r == LITRYN_OK && i < view->owner_count; ++i)
    {
        const litryn_publishing_owner *o = view->owners + i;
        if (o->kind != LITRYN_PUBLISHING_OWNER_ARTWORK || o->instance || o->drawn[0] ||
            !written_name(o->id))
        {
            continue;
        }
        litryn_language_name name = {.name = o->id,
                                     .thing = "artwork",
                                     .called = true,
                                     .named = true,
                                     .stands = LITRYN_STANDS_PICTURE,
                                     .holds = LITRYN_HOLDS_USE,
                                     .first = m->names->inputs.length};
        for (; r == LITRYN_OK && k < view->input_count && view->inputs[k].owner <= i; ++k)
        {
            const bool its = view->inputs[k].owner == i;
            r = its ? add_artwork_input(m, view, k, &entry) : r;
            name.input_count += its;
        }
        r = r == LITRYN_OK ? add(m, name) : r;
    }
    return r;
}

static litryn_result add_command(maker *m, const char *library,
                                 const litryn_command_manifest_entry *e)
{
    static const litryn_stands stands[] = {[LITRYN_COMMAND_RETURNS_INLINE] = LITRYN_STANDS_INLINE,
                                           [LITRYN_COMMAND_RETURNS_BLOCKS] = LITRYN_STANDS_BLOCK,
                                           [LITRYN_COMMAND_RETURNS_VISUAL] = LITRYN_STANDS_PICTURE};
    static const litryn_holds holds[] = {[LITRYN_COMMAND_TAKES_NONE] = LITRYN_HOLDS_NOTHING,
                                         [LITRYN_COMMAND_TAKES_INLINE] = LITRYN_HOLDS_LINES,
                                         [LITRYN_COMMAND_TAKES_BLOCKS] = LITRYN_HOLDS_BLOCKS};
    const bool value = !e->has_body || e->returns == LITRYN_COMMAND_RETURNS_VALUE;
    litryn_language_name name = {.thing = "",
                                 .says = "",
                                 .called = true,
                                 .stands = value ? LITRYN_STANDS_NOWHERE : stands[e->returns],
                                 .holds = holds[e->takes],
                                 .subject = "",
                                 .first = m->names->inputs.length};
    if (!e->has_body)
    {
        /* Reckoned from its inputs, a number of any kind. */
        name.thing = "number";
    }
    else if (value)
    {
        /* What it gives is what its name would. */
        const char *type = e->result_integer ? "integer" : litryn_command_type_name(e->result);
        name.thing = strcmp(type, "paint") ? type_named(type)->names : "gradient";
        name.kinds = type_named(type)->kinds;
    }
    litryn_spelling_cut(&m->spelled, 0);
    litryn_result r = library ? litryn_spelling_add(&m->spelled, library) : LITRYN_OK;
    r = r == LITRYN_OK && library ? litryn_spelling_add(&m->spelled, ".") : r;
    r = r == LITRYN_OK ? litryn_spelling_append(&m->spelled, e->id.data, e->id.length) : r;
    r = r == LITRYN_OK ? litryn_held_text_copy(&m->names->texts, m->spelled.bytes, &name.name) : r;
    const size_t count = litryn_command_signature_count(e->signature);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_command_field f;
        const char *input = "";
        const char *written = "";
        r = litryn_command_signature_field(e->signature, i, &f);
        if (r != LITRYN_OK || f.ordered)
        {
            continue;
        }
        for (size_t k = 0; r == LITRYN_OK && k < f.choice_count; ++k)
        {
            r = add_choice(m, (const char *)f.choices[k].data, f.choices[k].length);
        }
        r = r == LITRYN_OK
                ? litryn_held_text_hold(&m->names->texts, f.name.data, f.name.length, &input)
                : r;
        r = r == LITRYN_OK ? hold_written(m, f.written, &written) : r;
        r = r == LITRYN_OK ? add_input(m, name.name, input,
                                       f.integer ? "integer" : litryn_command_type_name(f.type),
                                       f.has_default ? written : NULL)
                           : r;
        name.subject = f.subject ? input : name.subject;
        ++name.input_count;
    }
    return r == LITRYN_OK ? litryn_vector_push(&m->names->all, &name, sizeof(name)) : r;
}

/* The commands of a manifest, those of `library` under its name; NULL: the document's own. */
static litryn_result add_commands(maker *m, const char *library,
                                  const litryn_command_manifest *manifest)
{
    const size_t count = manifest ? litryn_command_manifest_count(manifest) : 0;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_command_manifest_entry e;
        r = litryn_command_manifest_entry_at(manifest, i, &e);
        r = r == LITRYN_OK ? add_command(m, library, &e) : r;
    }
    return r;
}

static litryn_result add_libraries(maker *m, const litryn_publishing_view *view)
{
    const maker own = *m;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < view->use_count; ++i)
    {
        const litryn_library_view library = litryn_library_module_view(view->uses[i].module);
        m->source = library.source;
        m->source_id = library.source_id;
        m->authored = library.authored;
        r = add_commands(m, view->uses[i].library, library.manifest);
    }
    m->source = own.source;
    m->source_id = own.source_id;
    m->authored = own.authored;
    return r;
}

/* What a reference may name: an element with an id in the text, and a page, a frame or a text. */
static litryn_result add_places(maker *m, const litryn_publishing *graph)
{
    static const char *const things[] = {[LITRYN_PUBLISHING_ELEMENT_NONE] = "place",
                                         [LITRYN_PUBLISHING_ELEMENT_PAGE] = "page",
                                         [LITRYN_PUBLISHING_ELEMENT_FRAME] = "frame",
                                         [LITRYN_PUBLISHING_ELEMENT_STORY] = "story",
                                         [LITRYN_PUBLISHING_ELEMENT_OBJECT] = "object"};
    litryn_result r = LITRYN_OK;
    size_t at = 0;
    litryn_publishing_element kind = LITRYN_PUBLISHING_ELEMENT_NONE;
    for (const char *id;
         r == LITRYN_OK && (id = litryn_publishing_element_next(graph, &at, &kind));)
    {
        r = add_named(m, id, things[kind], NULL);
    }
    litryn_semantic_cursor cursor = litryn_semantic_from(litryn_publishing_semantics(graph), 0, 0);
    for (const litryn_semantic_entry *e; r == LITRYN_OK && (e = litryn_semantic_next(&cursor));)
    {
        const char *says = "";
        r = written_name(e->label) ? litryn_held_text_copy(&m->names->texts, e->title, &says) : r;
        r = r == LITRYN_OK ? add_named(m, e->label, "place", says) : r;
    }
    return r;
}

static int by_name(const void *left, const void *right)
{
    const litryn_language_name *a = left;
    const litryn_language_name *b = right;
    const int order = strcmp(a->name, b->name);
    return order ? order : strcmp(a->thing, b->thing);
}

/* In the order of their bytes, each once: the faces of a family are declared one by one. */
static void put_in_order(litryn_vector *all)
{
    litryn_language_name *names = all->data;
    size_t kept = 0;
    if (all->length > 1)
    {
        qsort(names, all->length, sizeof(*names), by_name);
    }
    for (size_t i = 0; i < all->length; ++i)
    {
        if (!kept || by_name(names + kept - 1, names + i))
        {
            names[kept++] = names[i];
        }
    }
    all->length = kept;
}

static litryn_result names_init(litryn_language_names *names, litryn_allocator allocator)
{
    litryn_held_text_init(&names->texts, allocator);
    const litryn_result r = litryn_vector_init(&names->all, allocator, sizeof(litryn_language_name),
                                               _Alignof(litryn_language_name));
    return r == LITRYN_OK ? litryn_vector_init(&names->inputs, allocator, sizeof(litryn_value_row),
                                               _Alignof(litryn_value_row))
                          : r;
}

/* Bytes of the text, held; "" for none. */
static litryn_result hold_bytes(litryn_language_names *names, const litryn_source *source,
                                litryn_language_bytes bytes, const char **out)
{
    char *text = NULL;
    *out = "";
    litryn_result r =
        bytes.length ? litryn_held_text_make(&names->texts, bytes.length, &text) : LITRYN_OK;
    if (r == LITRYN_OK && text)
    {
        r = litryn_source_copy(source, litryn_source_revision(source), bytes.start, bytes.length,
                               text);
        *out = text;
    }
    return r;
}

/* Bytes of the text as the name of a `thing`; no bytes name none. */
static litryn_result add_bytes(litryn_language_names *names, const litryn_source *source,
                               litryn_language_bytes bytes, const char *thing)
{
    litryn_language_name name = {.thing = thing, .says = "", .subject = "", .named = true};
    const litryn_result r = hold_bytes(names, source, bytes, &name.name);
    return r == LITRYN_OK && bytes.length ? litryn_vector_push(&names->all, &name, sizeof(name))
                                          : r;
}

/* The names a call gives to what others name by them: its own, and the layers `\document` lists. */
static litryn_result add_written(litryn_language_names *names, const litryn_source *source,
                                 const litryn_syntax_tree *syntax, const litryn_language_call *call)
{
    static const struct
    {
        const char *command, *thing;
    } naming[] = {{"style", "style"}, {"font", "family"}, {"page", "page"},
                  {"frame", "frame"}, {"story", "story"}, {"paginate", "story"}};

    for (size_t i = 0; i < sizeof(naming) / sizeof(*naming); ++i)
    {
        if (litryn_language_spells(source, call->name, naming[i].command))
        {
            const litryn_language_bytes own = litryn_language_value(source, syntax, call, NULL);
            return add_bytes(names, source, litryn_language_unquoted(source, own), naming[i].thing);
        }
    }
    litryn_result r = LITRYN_OK;
    litryn_language_bytes layer;
    for (size_t at = LITRYN_SYNTAX_NONE;
         r == LITRYN_OK && litryn_language_next_layer(source, syntax, call, &at, &layer);)
    {
        r = add_bytes(names, source, layer, "layer");
    }
    return r;
}

/* The type of the default `written` at a node, a name of input_types: an operation's is that of the
 * first of its operands that is no plain number. */
static const char *type_of(const litryn_syntax_tree *syntax, size_t node, const char *written)
{
    litryn_syntax_node_info info;
    const size_t start = litryn_syntax_tree_node(syntax, node, &info) == LITRYN_OK ? info.start : 0;
    /* What is in a node follows it. */
    for (const size_t end = start + strlen(written);
         litryn_syntax_tree_node(syntax, node, &info) == LITRYN_OK && info.start < end; ++node)
    {
        const char *at = written + (info.start - start);
        switch (info.kind)
        {
            case LITRYN_SYNTAX_STRING:
                return "string";
            case LITRYN_SYNTAX_BOOLEAN:
                return "boolean";
            case LITRYN_SYNTAX_PERCENTAGE:
                return "percentage";
            case LITRYN_SYNTAX_QUANTITY:
                return info.length > 3 && !memcmp(at + info.length - 3, "deg", 3) ? "angle"
                                                                                  : "length";
            case LITRYN_SYNTAX_SEQUENCE:
                return "list";
            case LITRYN_SYNTAX_COLOR:
            case LITRYN_SYNTAX_RECORD:
                return "color";
            case LITRYN_SYNTAX_SYMBOL:
                return "symbol";
            default:
                break;
        }
    }
    return "number";
}

/* The input of `of` that an entry of `inputs:` declares: by a type, a `\\choice` or a default. */
static litryn_result add_entry(maker *m, const litryn_syntax_tree *syntax, const char *of,
                               size_t entry)
{
    const litryn_language_bytes label = litryn_language_label(syntax, entry);
    const size_t given = litryn_language_given(syntax, entry);
    const char *input = "";
    const char *written = "";
    litryn_syntax_node_info info;
    litryn_language_call call;
    if (!label.length || litryn_syntax_tree_node(syntax, given, &info) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    litryn_result r = hold_bytes(m->names, m->source, label, &input);
    r = r == LITRYN_OK ? hold_bytes(m->names, m->source,
                                    (litryn_language_bytes){info.start, info.length}, &written)
                       : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool typed = !strcmp(type_named(written)->name, written);
    const char *type = typed ? written : type_of(syntax, given, written);
    if (litryn_language_call_of(syntax, given, &call) &&
        litryn_language_spells(m->source, call.name, "choice"))
    {
        type = "choice";
        /* The names in it are what it chooses from. */
        for (size_t node = given;
             r == LITRYN_OK && litryn_syntax_tree_node(syntax, node, &info) == LITRYN_OK &&
             info.start < call.whole.start + call.whole.length;
             ++node)
        {
            const char *at = written + (info.start - call.whole.start);
            r = info.kind == LITRYN_SYNTAX_SYMBOL ? add_choice(m, at, info.length) : r;
        }
    }
    return r == LITRYN_OK ? add_input(m, of, input, type, typed ? NULL : written) : r;
}

/* The command that a call at the root declares, with its inputs, whatever else of it cannot be read
 * yet: what it gives is not known then. A graph keeps an artwork that has a problem. */
static litryn_result add_declared(maker *m, const litryn_syntax_tree *syntax,
                                  const litryn_language_call *call)
{
    const litryn_language_bytes own = litryn_language_value(m->source, syntax, call, NULL);
    if (!own.length || !litryn_language_spells(m->source, call->name, "command"))
    {
        return LITRYN_OK;
    }
    litryn_language_name name = {.thing = "",
                                 .says = "",
                                 .called = true,
                                 .stands = LITRYN_STANDS_NOWHERE,
                                 .holds = LITRYN_HOLDS_BLOCKS,
                                 .subject = "",
                                 .first = m->names->inputs.length};
    litryn_result r = hold_bytes(m->names, m->source, own, &name.name);
    const size_t inputs = litryn_language_given(
        syntax, litryn_language_entry(m->source, syntax, call->arguments, "inputs", SIZE_MAX));
    for (size_t entry = litryn_language_child(syntax, inputs);
         r == LITRYN_OK && entry != LITRYN_SYNTAX_NONE;
         entry = litryn_language_after(syntax, entry))
    {
        r = add_entry(m, syntax, name.name, entry);
    }
    name.input_count = m->names->inputs.length - name.first;
    return r == LITRYN_OK ? litryn_vector_push(&m->names->all, &name, sizeof(name)) : r;
}

/* The texts of a graph, those of one file met in its order. */
typedef struct file_texts
{
    const litryn_vector *all; /* litryn_publishing_text_origin, of every file; NULL: not known. */
    litryn_u32 entry;
    size_t next;
} file_texts;

/* The place of a call's text among them, NULL for none: it may lie in no text of the graph. */
static const litryn_publishing_text_origin *text_at(file_texts *of,
                                                    const litryn_language_call *call)
{
    const litryn_publishing_text_origin *all = of->all ? of->all->data : NULL;
    const size_t count = of->all ? of->all->length : 0;
    while (of->next < count && (all[of->next].at.source_entry != of->entry ||
                                all[of->next].at.start < call->whole.start))
    {
        of->next += all[of->next].children + 1;
    }
    return of->next < count && all[of->next].at.start - call->whole.start < call->whole.length
               ? all + of->next
               : NULL;
}

/* Leaves the calls in a body to be read: of a text of the graph those of its listed children. */
static litryn_result leave_body(litryn_vector *waiting, const litryn_syntax_tree *syntax,
                                const litryn_language_call *call,
                                const litryn_publishing_text_origin *text)
{
    const litryn_language_calls all = litryn_language_calls_in(syntax, call->body);
    litryn_result r = text ? LITRYN_OK : litryn_vector_push(waiting, &all, sizeof(all));
    for (size_t i = 0; text && r == LITRYN_OK && i < text->children; ++i)
    {
        const litryn_authored_origin *at = &text[i + 1].at;
        const litryn_language_calls its = litryn_language_calls_within(
            syntax, call->body, (litryn_language_bytes){at->start, at->length});
        r = litryn_vector_push(waiting, &its, sizeof(its));
    }
    return r;
}

litryn_result litryn_language_names_write(litryn_allocator allocator, const litryn_source *source,
                                          const litryn_syntax_tree *syntax,
                                          const litryn_vector *texts, litryn_u32 entry,
                                          litryn_language_names *names)
{
    litryn_vector waiting; /* litryn_language_calls still to be read, the file's own first. */
    maker m = {.names = names, .source = source};
    file_texts of = {.all = texts, .entry = entry};
    const litryn_language_calls own =
        litryn_language_calls_in(syntax, litryn_syntax_tree_root(syntax));
    litryn_result r = names->all.element_size ? LITRYN_OK : names_init(names, allocator);
    r = r == LITRYN_OK ? litryn_vector_init(&waiting, allocator, sizeof(litryn_language_calls),
                                            _Alignof(litryn_language_calls))
                       : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    maker_init(&m, allocator);
    r = litryn_vector_push(&waiting, &own, sizeof(own));
    for (bool root = true; r == LITRYN_OK && waiting.length; root = false)
    {
        litryn_language_calls calls =
            ((const litryn_language_calls *)waiting.data)[--waiting.length];
        for (litryn_language_call call; r == LITRYN_OK && litryn_language_next_call(&calls, &call);)
        {
            const litryn_built_in_command *command = litryn_language_built_in(source, call.name);
            /* What an artwork names is its own. */
            const bool holds = command && call.body != LITRYN_SYNTAX_NONE &&
                               (command->holds & (LITRYN_STANDS_PAGE | LITRYN_STANDS_FRAME)) &&
                               strcmp(command->name, "artwork");
            r = command ? add_written(names, source, syntax, &call) : r;
            r = r == LITRYN_OK && command && root ? add_declared(&m, syntax, &call) : r;
            r = r == LITRYN_OK && holds
                    ? leave_body(&waiting, syntax, &call, root ? text_at(&of, &call) : NULL)
                    : r;
        }
    }
    maker_destroy(&m);
    litryn_vector_destroy(&waiting);
    put_in_order(&names->all);
    return r;
}

litryn_result litryn_language_names_make(litryn_allocator allocator, const litryn_source *source,
                                         litryn_source_id id,
                                         const litryn_authored_result *authored,
                                         const litryn_publishing *graph, litryn_language_names *out)
{
    maker m = {.names = out, .source = source, .source_id = id, .authored = authored};
    litryn_publishing_view view;
    *out = (litryn_language_names){0};
    maker_init(&m, allocator);
    litryn_result r = names_init(out, allocator);
    r = r == LITRYN_OK ? litryn_publishing_get(graph, &view) : r;
    r = r == LITRYN_OK ? add_values(&m, view.values, view.value_count) : r;
    r = r == LITRYN_OK ? add_values(&m, view.fields, view.field_count) : r;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count; ++i)
    {
        r = add_named(&m, view.styles[i].id, "style", NULL);
    }
    for (size_t i = 0; r == LITRYN_OK && i < view.font_count; ++i)
    {
        /* A family may be called anything. */
        r = add(&m, (litryn_language_name){
                        .name = view.fonts[i].family, .thing = "family", .named = true});
    }
    for (size_t i = 0; r == LITRYN_OK && i < view.document_layer_count; ++i)
    {
        r = add_named(&m, view.document_layers[i], "layer", NULL);
    }
    r = r == LITRYN_OK ? add_artworks(&m, &view) : r;
    r = r == LITRYN_OK ? add_commands(&m, NULL, litryn_publishing_commands(graph, 0)) : r;
    r = r == LITRYN_OK ? add_libraries(&m, &view) : r;
    r = r == LITRYN_OK ? add_places(&m, graph) : r;
    maker_destroy(&m);
    if (r != LITRYN_OK)
    {
        litryn_language_names_destroy(out);
        return r;
    }
    put_in_order(&out->all);
    return LITRYN_OK;
}

litryn_result
litryn_language_names_write_book(litryn_allocator allocator, const litryn_source *source,
                                 const litryn_syntax_tree *syntax, const litryn_library_book *book,
                                 const litryn_authored_result *authored,
                                 const litryn_publishing *graph, litryn_language_names *names)
{
    litryn_vector places;
    litryn_result r = litryn_vector_init(&places, allocator, sizeof(litryn_publishing_text_origin),
                                         _Alignof(litryn_publishing_text_origin));
    r = r == LITRYN_OK && graph ? litryn_publishing_text_origins(graph, authored, &places) : r;
    const litryn_vector *texts = graph ? &places : NULL;
    r = r == LITRYN_OK ? litryn_language_names_write(allocator, source, syntax, texts, 0, names)
                       : r;
    for (size_t i = 0; r == LITRYN_OK && book && i < book->count; ++i)
    {
        const litryn_library_view file = litryn_library_module_view(book->files[i].module);
        r = file.syntax && !book->files[i].used
                ? litryn_language_names_write(allocator, file.source, file.syntax, texts,
                                              (litryn_u32)i + 1, names)
                : r;
    }
    litryn_vector_destroy(&places);
    return r;
}

void litryn_language_names_destroy(litryn_language_names *names)
{
    litryn_vector_destroy(&names->all);
    litryn_vector_destroy(&names->inputs);
    litryn_held_text_destroy(&names->texts);
    *names = (litryn_language_names){0};
}

static bool same_name(const litryn_language_name *a, const litryn_language_name *b)
{
    return !by_name(a, b) && a->kinds == b->kinds && a->named == b->named &&
           a->called == b->called && a->stands == b->stands && a->holds == b->holds &&
           a->first == b->first && a->input_count == b->input_count &&
           !strcmp(a->subject, b->subject);
}

static bool same_input(const litryn_value_row *a, const litryn_value_row *b)
{
    return a->kinds == b->kinds && !strcmp(a->context, b->context) &&
           !strcmp(a->property, b->property) && !strcmp(a->expected, b->expected) &&
           !strcmp(a->words, b->words) && !strcmp(a->names, b->names);
}

bool litryn_language_names_same(const litryn_language_names *a, const litryn_language_names *b)
{
    const litryn_language_name *names[] = {a->all.data, b->all.data};
    const litryn_value_row *inputs[] = {a->inputs.data, b->inputs.data};
    bool same = a->all.length == b->all.length && a->inputs.length == b->inputs.length;
    for (size_t i = 0; same && i < a->all.length; ++i)
    {
        same = same_name(names[0] + i, names[1] + i);
    }
    for (size_t i = 0; same && i < a->inputs.length; ++i)
    {
        same = same_input(inputs[0] + i, inputs[1] + i);
    }
    return same;
}

/* Whether each of `before` is among `names`, as the same thing. */
static bool has_all(const litryn_language_names *names, const litryn_language_names *before)
{
    const litryn_language_name *all = names->all.data;
    const litryn_language_name *known = before->all.data;
    size_t at = 0;
    for (size_t i = 0; i < before->all.length; ++i)
    {
        while (at < names->all.length && by_name(all + at, known + i) < 0)
        {
            ++at;
        }
        if (at == names->all.length || by_name(all + at, known + i))
        {
            return false;
        }
    }
    return true;
}

void litryn_language_scope_read(litryn_language_scope *scope, litryn_language_names *declared,
                                bool whole)
{
    litryn_language_names *lists = scope->lists;
    const size_t list = whole || has_all(declared, lists + LITRYN_LANGUAGE_WHOLE)
                            ? LITRYN_LANGUAGE_WHOLE
                            : LITRYN_LANGUAGE_NOW;
    litryn_language_names_destroy(lists + LITRYN_LANGUAGE_NOW);
    litryn_language_names_destroy(lists + list);
    lists[list] = *declared;
    *declared = (litryn_language_names){0};
}

void litryn_language_scope_written(litryn_language_scope *scope, litryn_language_names *written)
{
    litryn_language_names_destroy(scope->lists + LITRYN_LANGUAGE_WRITTEN);
    scope->lists[LITRYN_LANGUAGE_WRITTEN] = *written;
    *written = (litryn_language_names){0};
}

void litryn_language_scope_destroy(litryn_language_scope *scope)
{
    for (size_t i = 0; i < LITRYN_LANGUAGE_LISTS; ++i)
    {
        litryn_language_names_destroy(scope->lists + i);
    }
}

litryn_language_scope litryn_language_scope_now(const litryn_language_scope *scope, bool read)
{
    const litryn_language_names *lists = scope->lists;
    /* Those that are whole take the place of any before. */
    const size_t list =
        lists[LITRYN_LANGUAGE_NOW].all.element_size ? LITRYN_LANGUAGE_NOW : LITRYN_LANGUAGE_WHOLE;
    litryn_language_scope now = {0};
    now.lists[LITRYN_LANGUAGE_NOW] = read ? lists[list] : (litryn_language_names){0};
    now.lists[LITRYN_LANGUAGE_WRITTEN] = lists[LITRYN_LANGUAGE_WRITTEN];
    return now;
}

const litryn_value_row *litryn_language_inputs(const litryn_language_names *names,
                                               const litryn_language_name *name)
{
    return (const litryn_value_row *)names->inputs.data + name->first;
}

const litryn_language_name *litryn_language_names_find(const litryn_language_names *names,
                                                       const char *name, size_t *count)
{
    const litryn_language_name *all = names->all.data;
    size_t low = 0;
    size_t high = names->all.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (strcmp(all[middle].name, name) < 0)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    for (high = low; high < names->all.length && !strcmp(all[high].name, name); ++high)
    {
    }
    *count = high - low;
    return *count ? all + low : NULL;
}
