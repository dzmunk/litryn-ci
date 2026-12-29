#include "language_meaning.h"
#include "syntax_internal.h"
#include <string.h>

/* Where what a word names is declared, read from the texts of its document as they are written, so
 * that one with a mistake in it is answered too. */

typedef struct declaration
{
    litryn_language_text text;
    litryn_language_call call; /* The one that declares it, */
    litryn_language_bytes
        whole;                  /* all of that, or its entry in one that declares several things, */
    litryn_language_bytes name; /* and the name there. */
} declaration;

/* A text being read: its calls at the root from the one reached on. */
typedef struct open_text
{
    litryn_language_text text;
    litryn_language_calls calls;
} open_text;

typedef struct finder
{
    const litryn_language_caret *caret;
    litryn_vector open;  /* open_text: the one being read, last, and those that include it. */
    litryn_vector read;  /* const litryn_source *: every one so far. */
    litryn_vector found; /* declaration */
} finder;

static litryn_language_text own_text(const litryn_language_view *view)
{
    return (litryn_language_text){view->uri, view->source, view->syntax, view->lines};
}

static litryn_result text_at(const finder *f, const char *path, litryn_language_text *out)
{
    const litryn_language_host *host = &f->caret->view.host;
    *out = (litryn_language_text){0};
    return host->text ? host->text(host->user, path, out) : LITRYN_OK;
}

/* Goes on with the text at `path`, once. */
static litryn_result open_at(finder *f, const char *path)
{
    open_text opened;
    litryn_result r = text_at(f, path, &opened.text);
    const litryn_source *const *read = f->read.data;
    bool fresh = r == LITRYN_OK && opened.text.syntax;
    for (size_t i = 0; fresh && i < f->read.length; ++i)
    {
        fresh = read[i] != opened.text.source;
    }
    if (!fresh)
    {
        return r;
    }
    const litryn_syntax_tree *syntax = opened.text.syntax;
    opened.calls = litryn_language_calls_in(syntax, litryn_syntax_tree_root(syntax));
    r = litryn_vector_append(&f->read, &opened.text.source, 1);
    return r == LITRYN_OK ? litryn_vector_push(&f->open, &opened, sizeof(opened)) : r;
}

/* And with the file that a call names. */
static litryn_result open_named(finder *f, const declaration *by)
{
    bool include = false;
    litryn_spelling path;
    const litryn_language_bytes named =
        litryn_language_path_named(by->text.source, by->text.syntax, &by->call, &include);
    litryn_spelling_init(&path, f->caret->view.allocator);
    litryn_result r = litryn_language_spell(by->text.source, named, &path);
    r = r == LITRYN_OK && named.length ? open_at(f, path.bytes) : r;
    litryn_spelling_destroy(&path);
    return r;
}

/* The next call at the root of the texts, those of an included one where its `\include` stands:
 * *any false after the last. */
static litryn_result next_root(finder *f, declaration *out, bool *any)
{
    litryn_result r = LITRYN_OK;
    *any = false;
    while (r == LITRYN_OK && !*any && f->open.length)
    {
        open_text *last = (open_text *)f->open.data + f->open.length - 1;
        *out = (declaration){.text = last->text};
        if (!litryn_language_next_call(&last->calls, &out->call))
        {
            --f->open.length;
            continue;
        }
        out->whole = out->call.whole;
        *any = !litryn_language_spells(last->text.source, out->call.name, "include");
        r = *any ? r : open_named(f, out);
    }
    return r;
}

/* The entry of `list` called `name`, as what declares it: its value's node, a record's maybe. */
static bool in_entry(declaration *d, size_t list, const char *name, size_t *value)
{
    litryn_syntax_node_info entry;
    litryn_syntax_node_info label;
    const litryn_syntax_tree *syntax = d->text.syntax;
    const size_t node = litryn_language_entry(d->text.source, syntax, list, name, SIZE_MAX);
    if (litryn_syntax_tree_node(syntax, node, &entry) != LITRYN_OK ||
        litryn_syntax_tree_node(syntax, litryn_language_child(syntax, node), &label) != LITRYN_OK)
    {
        return false;
    }
    d->whole = (litryn_language_bytes){entry.start, entry.length};
    d->name = (litryn_language_bytes){label.start, label.length};
    *value = litryn_language_given(syntax, node);
    return true;
}

/* A name's parts, `pen` and `dash` of `pen.dash`: each ends in a NUL, the last at `end`. */
typedef struct parts
{
    const char *part, *end;
} parts;

static parts split(litryn_spelling *name)
{
    for (char *dot = strchr(name->bytes, '.'); dot; dot = strchr(dot + 1, '.'))
    {
        *dot = 0;
    }
    return (parts){name->bytes, name->bytes + name->length};
}

static bool next_part(parts *p)
{
    p->part += strlen(p->part);
    const bool more = p->part < p->end;
    p->part += more;
    return more;
}

/* Whether a call is what a name is of, `d` then the place of it. */
typedef bool (*is_named)(declaration *d, parts name);

/* The calls that a name is of among those still to be read, the first of them or every one. */
static litryn_result look_on(finder *f, is_named is, parts name, bool every)
{
    declaration d;
    bool any = true;
    litryn_result r = LITRYN_OK;
    while (r == LITRYN_OK && any && (every || !f->found.length))
    {
        r = next_root(f, &d, &any);
        r = r == LITRYN_OK && any && is(&d, name) ? litryn_vector_push(&f->found, &d, sizeof(d))
                                                  : r;
    }
    return r;
}

/* And among all of the document's. */
static litryn_result look(finder *f, is_named is, parts name, bool every)
{
    const litryn_result r = open_at(f, "");
    return r == LITRYN_OK ? look_on(f, is, name, every) : r;
}

/* Whether a call gives the name in its subject, for others to use, and as what: an element's `id`,
 * a font's `family`, a library's or another declaration's `name`. */
static bool gives(declaration *d, const char *subject, const char *name)
{
    const litryn_source *source = d->text.source;
    const litryn_built_in_command *command = litryn_language_built_in(source, d->call.name);
    if (!command || strcmp(command->subject, subject) != 0)
    {
        return false;
    }
    d->name = litryn_language_unquoted(
        source, litryn_language_value(source, d->text.syntax, &d->call, NULL));
    return litryn_language_spells(source, d->name, name);
}

/* A declaration, or in a `\let` the entry that the parts lead to, a record's in a record's, as far
 * as they are written there. */
static bool is_declaration(declaration *d, parts name)
{
    size_t list = d->call.arguments;
    if (!litryn_language_spells(d->text.source, d->call.name, "let"))
    {
        return gives(d, "library", name.part) || gives(d, "name", name.part);
    }
    const bool found = in_entry(d, list, name.part, &list);
    while (found && next_part(&name) && in_entry(d, list, name.part, &list))
    {
    }
    return found;
}

/* The first call with that id from the one at the root on, in it. */
static bool is_element(declaration *d, parts name)
{
    litryn_syntax_walk walk;
    litryn_syntax_node_info info;
    size_t child;
    size_t next;
    size_t node = d->call.node;
    const size_t end = d->call.whole.start + d->call.whole.length;
    /* The ids in an artwork are its own, and nothing names them. */
    if (litryn_language_spells(d->text.source, d->call.name, "artwork") ||
        litryn_syntax_walk_begin(d->text.syntax, node, &walk) != LITRYN_OK)
    {
        return false;
    }
    for (; litryn_syntax_walk_next(&walk, &info, &child, &next) && info.start < end; ++node)
    {
        if (info.kind == LITRYN_SYNTAX_CONSTRUCT &&
            litryn_language_call_of(d->text.syntax, node, &d->call) && gives(d, "id", name.part))
        {
            d->whole = d->call.whole;
            return true;
        }
    }
    return false;
}

/* A face of a family: each is declared by itself. */
static bool is_face(declaration *d, parts name)
{
    return gives(d, "family", name.part);
}

/* The layer of that name, where `\document` lists it. */
static bool is_layer(declaration *d, parts name)
{
    size_t layers = LITRYN_SYNTAX_NONE;
    litryn_syntax_node_info info;
    const litryn_syntax_tree *syntax = d->text.syntax;
    if (!litryn_language_spells(d->text.source, d->call.name, "document") ||
        !in_entry(d, d->call.arguments, "layers", &layers))
    {
        return false;
    }
    for (size_t child = litryn_language_child(syntax, layers);
         litryn_syntax_tree_node(syntax, child, &info) == LITRYN_OK;
         child = litryn_language_after(syntax, child))
    {
        d->name = d->whole = (litryn_language_bytes){info.start, info.length};
        if (litryn_language_spells(d->text.source, d->name, name.part))
        {
            return true;
        }
    }
    return false;
}

/* The one of the document's declarations that a name is of, or of a library's after its name. */
static litryn_result find_name(finder *f, parts name)
{
    litryn_result r = look(f, is_declaration, name, false);
    declaration *found = f->found.data;
    if (r == LITRYN_OK && f->found.length && gives(found, "library", name.part) && next_part(&name))
    {
        const declaration library = *found;
        f->found.length = 0;
        f->open.length = 0;
        r = open_named(f, &library);
        r = r == LITRYN_OK ? look_on(f, is_declaration, name, false) : r;
    }
    return r;
}

/* The input `name` of the declaration at `d`, for its place. */
static bool in_inputs(declaration *d, const char *name)
{
    size_t inputs = LITRYN_SYNTAX_NONE;
    size_t value = LITRYN_SYNTAX_NONE;
    return in_entry(d, d->call.arguments, "inputs", &inputs) && in_entry(d, inputs, name, &value);
}

/* The input `name` of the command that is called at the caret. */
static litryn_result find_input(finder *f, const char *name)
{
    litryn_spelling called;
    litryn_spelling_init(&called, f->caret->view.allocator);
    litryn_result r =
        litryn_language_spell(f->caret->view.source, f->caret->place.call.name, &called);
    r = r == LITRYN_OK ? find_name(f, split(&called)) : r;
    f->found.length = f->found.length && in_inputs(f->found.data, name);
    litryn_spelling_destroy(&called);
    return r;
}

/* What an option's value names, `row` what it may be. */
static litryn_result find_value(finder *f, const litryn_value_row *row, litryn_spelling *name)
{
    static const struct
    {
        const char *thing;
        bool string;
        is_named is; /* NULL: a declaration's name, a library's before it maybe. */
    } things[] = {
        {"family", true, is_face},   {"layer", false, is_layer},   {"place", false, is_element},
        {"page", false, is_element}, {"frame", false, is_element}, {"story", false, is_element},
        {"style", false, NULL},      {"artwork", false, NULL},     {"number", false, NULL},
        {"colour", false, NULL},     {"line", false, NULL},        {"gradient", false, NULL},
        {"list", false, NULL},       {"outline", false, NULL},     {"record", false, NULL},
        {"string", false, NULL}};

    const bool quoted = f->caret->place.quoted;
    if (quoted && (litryn_value_row_names(row, "library file") ||
                   litryn_value_row_names(row, "chapter file")))
    {
        declaration file = {0};
        const litryn_result r = text_at(f, name->bytes, &file.text);
        return r == LITRYN_OK && file.text.source
                   ? litryn_vector_push(&f->found, &file, sizeof(file))
                   : r;
    }
    for (size_t i = 0; i < sizeof(things) / sizeof(*things); ++i)
    {
        if (quoted == things[i].string && litryn_value_row_names(row, things[i].thing))
        {
            return !things[i].is ? find_name(f, split(name))
                                 : look(f, things[i].is, (parts){.part = name->bytes}, quoted);
        }
    }
    return LITRYN_OK;
}

/* Whether the value at the caret is the name that its call declares something by. */
static bool declares(const litryn_language_caret *c)
{
    static const char *const subjects[] = {"id", "name", "library", "family"};
    const char *subject = c->command.built_in ? c->command.built_in->subject : "";
    bool is = false;
    for (size_t i = 0; !is && i < sizeof(subjects) / sizeof(*subjects); ++i)
    {
        is = !strcmp(subject, subjects[i]) && !strcmp(c->option.bytes, subject);
    }
    return is;
}

/* What `name` is, the word at the caret as far as the part of it the caret is in. */
static litryn_result find(finder *f, litryn_spelling *name)
{
    const litryn_language_caret *c = f->caret;
    const litryn_language_place *place = &c->place;
    const litryn_value_row *row = litryn_language_caret_row(c);
    declaration here = {.text = own_text(&c->view),
                        .call = place->call,
                        .whole = place->call.whole,
                        .name = place->word};
    declaration in = here;
    size_t value = LITRYN_SYNTAX_NONE;
    if (c->labelled && !litryn_language_name_given(c->command, c->option.bytes))
    {
        return c->command.built_in || place->option.length ? LITRYN_OK : find_input(f, name->bytes);
    }
    if (c->labelled ? in_entry(&here, place->list, name->bytes, &value) : row && declares(c))
    {
        return litryn_vector_push(&f->found, &here, sizeof(here));
    }
    if (!place->quoted && litryn_language_declaring(&c->view, place, &in.call) &&
        in_inputs(&in, name->bytes))
    {
        return litryn_vector_push(&f->found, &in, sizeof(in));
    }
    return place->called ? find_name(f, split(name)) : row ? find_value(f, row, name) : LITRYN_OK;
}

/* The places of a text, as the client has them: they are found for the call where they are not at
 * hand. */
typedef struct target
{
    litryn_language_view view;
    litryn_line_index lines;
    litryn_vector bytes;
    litryn_source_projection *projection;
} target;

static litryn_result project(target *t, const litryn_source *source)
{
    const size_t length = litryn_source_length(source);
    const litryn_u64 revision = litryn_source_revision(source);
    litryn_result r = litryn_vector_init(&t->bytes, t->view.allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&t->bytes, length + 1) : r;
    r = r == LITRYN_OK && length ? litryn_source_copy(source, revision, 0, length, t->bytes.data)
                                 : r;
    r = r == LITRYN_OK
            ? litryn_source_projection_create(t->view.allocator, t->bytes.data, length, revision,
                                              SIZE_MAX, LITRYN_PROJECTION_COPY, &t->projection)
            : r;
    t->view.projection = t->projection;
    return r;
}

static litryn_result target_init(target *t, const litryn_language_view *asked,
                                 const litryn_language_text *text)
{
    *t = (target){.view = *asked};
    if (text->source == asked->source)
    {
        return LITRYN_OK;
    }
    t->view.source = text->source;
    if (!asked->lines)
    {
        return project(t, text->source);
    }
    t->view.lines = text->lines ? text->lines : &t->lines;
    return text->lines ? LITRYN_OK
                       : litryn_line_index_create(asked->allocator, text->source, &t->lines);
}

static void target_destroy(target *t)
{
    litryn_line_index_destroy(&t->lines);
    litryn_vector_destroy(&t->bytes);
    litryn_source_projection_destroy(t->projection);
}

static litryn_result put_range(const litryn_language_view *view, litryn_json_writer *w,
                               litryn_language_bytes bytes)
{
    return litryn_language_put_range(view, w, bytes.start, bytes.start + bytes.length);
}

/* One place, and what the client is told of it: with `word`, what is there and what it is. */
static litryn_result put_declaration(const litryn_language_view *asked, litryn_json_writer *w,
                                     const declaration *d, litryn_language_bytes word)
{
    target to;
    const bool linked = asked->client.linked;
    litryn_result r = target_init(&to, asked, &d->text);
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
    target_destroy(&to);
    return r;
}

static litryn_result finder_init(finder *f, const litryn_language_caret *caret)
{
    const litryn_allocator allocator = caret->view.allocator;
    *f = (finder){.caret = caret};
    litryn_result r =
        litryn_vector_init(&f->open, allocator, sizeof(open_text), _Alignof(open_text));
    r = r == LITRYN_OK ? litryn_vector_init(&f->read, allocator, sizeof(const litryn_source *),
                                            _Alignof(const litryn_source *))
                       : r;
    return r == LITRYN_OK ? litryn_vector_init(&f->found, allocator, sizeof(declaration),
                                               _Alignof(declaration))
                          : r;
}

static void finder_destroy(finder *f)
{
    litryn_vector_destroy(&f->open);
    litryn_vector_destroy(&f->read);
    litryn_vector_destroy(&f->found);
}

/* The part of a name that the caret is in, `*name` the name up to its end; a string is all one. */
static litryn_result part_at(const litryn_language_caret *c, litryn_spelling *name,
                             litryn_language_bytes *out)
{
    const litryn_language_place *place = &c->place;
    const litryn_result r = litryn_language_spell(c->view.source, place->word, name);
    size_t end = place->word.length;
    size_t start = 0;
    if (r == LITRYN_OK && !place->quoted)
    {
        const size_t at = c->at > place->word.start ? c->at - place->word.start : 0;
        end = at < end ? at + strcspn(name->bytes + at, ".") : end;
        litryn_spelling_cut(name, end);
        const char *dot = strrchr(name->bytes, '.');
        start = dot ? (size_t)(dot - name->bytes) + 1 : 0;
    }
    *out = (litryn_language_bytes){place->word.start + start, end - start};
    return r;
}

litryn_result litryn_language_define(const litryn_language_view *asked, const litryn_json *json,
                                     size_t params, litryn_json_writer *w)
{
    litryn_language_caret c;
    litryn_language_word on;
    litryn_language_bytes part = {0};
    litryn_spelling name;
    finder f;
    litryn_result r = litryn_language_caret_read(asked, json, params, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_spelling_init(&name, asked->allocator);
    r = finder_init(&f, &c);
    r = r == LITRYN_OK ? litryn_language_caret_word(&c, &on) : r;
    r = r == LITRYN_OK ? part_at(&c, &name, &part) : r;
    r = r == LITRYN_OK && name.length && !on.command.built_in && !on.own ? find(&f, &name) : r;
    const declaration *found = f.found.data;
    (void)litryn_json_put(w, f.found.length ? "[" : "null");
    for (size_t i = 0; r == LITRYN_OK && i < f.found.length; ++i)
    {
        (void)litryn_json_put(w, i ? "," : "");
        r = put_declaration(asked, w, found + i, part);
    }
    (void)litryn_json_put(w, f.found.length ? "]" : "");
    finder_destroy(&f);
    litryn_spelling_destroy(&name);
    litryn_language_caret_release(&c);
    return r == LITRYN_OK ? w->status : r;
}
