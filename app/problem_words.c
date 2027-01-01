#include "problem_words.h"
#include "language_offers.h"
#include "live_session.h"
#include "problem_text.h"
#include "utf8.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* `text` held whole, NULL when it was empty or could not be held (the words then say `lost`); the
 * spelling is done with. `spelled`: every part of it could be. */
static const char *held(litryn_problem_words *w, litryn_spelling *text, bool spelled)
{
    const char *whole = NULL;
    if (!spelled || (text->length && litryn_held_text_hold(w->texts, text->bytes, text->length,
                                                           &whole) != LITRYN_OK))
    {
        w->lost = true;
        whole = NULL;
    }
    litryn_spelling_destroy(text);
    return whole;
}

static bool put(litryn_spelling *text, const void *bytes, size_t length)
{
    return litryn_spelling_append(text, bytes, length) == LITRYN_OK;
}

static bool puts_text(litryn_spelling *text, const char *more)
{
    return litryn_spelling_add(text, more) == LITRYN_OK;
}

/* What an option written `property` takes: `min` in `word-spacing` takes … */
static litryn_result put_takes(litryn_spelling *out, const char *property,
                               const litryn_value_row *row)
{
    const char *part = strrchr(property, '.');
    const bool spelled =
        puts_text(out, "`") && puts_text(out, part ? part + 1 : property) &&
        (!part || (puts_text(out, "` in `") && put(out, property, (size_t)(part - property)))) &&
        puts_text(out, "` takes ") && puts_text(out, row->expected);
    return spelled ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
}

/* The commands that take an option: how many, and the first of them, the language's in the order
 * of their bytes before the document's. */
typedef struct takers
{
    struct
    {
        const char *library; /* It is called after this name; NULL for none. */
        const char *name;
        size_t length;
    } first[3];

    size_t count;
} takers;

static void find_built_in(const char *option, const litryn_built_in_command *owner, takers *t)
{
    const litryn_built_in_command *command;
    /* What is told at every letter is mostly a name that is misspelled, which no command has. */
    const bool known = litryn_value_matrix_has(option);
    for (size_t i = 0; known && (command = litryn_command_at(i)); ++i)
    {
        if (command == owner || !litryn_command_option(command->name, command->length, option))
        {
            continue;
        }
        size_t at = t->count < 3 ? t->count : 3;
        while (at > 0 && strcmp(command->name, t->first[at - 1].name) < 0)
        {
            --at;
            if (at < 2)
            {
                t->first[at + 1] = t->first[at];
            }
        }
        if (at < 3)
        {
            t->first[at].library = NULL;
            t->first[at].name = command->name;
            t->first[at].length = command->length;
        }
        ++t->count;
    }
}

/* Whether a command declared so has an input of that name; the body a call attaches is none. */
static bool has_input(const litryn_command_manifest_entry *e, const char *option)
{
    const size_t length = strlen(option);
    litryn_command_field field;
    for (size_t k = 0; k < litryn_command_signature_count(e->signature); ++k)
    {
        if (litryn_command_signature_field(e->signature, k, &field) == LITRYN_OK &&
            !field.ordered && field.name.length == length &&
            !memcmp(field.name.data, option, length))
        {
            return true;
        }
    }
    return false;
}

static void find_declared(const char *option, const litryn_publishing *graph, takers *t)
{
    litryn_publishing_view view;
    const size_t lists =
        graph && litryn_publishing_get(graph, &view) == LITRYN_OK ? view.use_count + 1 : 0;
    for (size_t k = 0; k < lists; ++k)
    {
        const litryn_command_manifest *manifest = litryn_publishing_commands(graph, k);
        litryn_command_manifest_entry e;
        for (size_t i = 0;
             manifest && litryn_command_manifest_entry_at(manifest, i, &e) == LITRYN_OK; ++i)
        {
            if (!has_input(&e, option))
            {
                continue;
            }
            if (t->count < 3)
            {
                t->first[t->count].library = k ? view.uses[k - 1].library : NULL;
                t->first[t->count].name = (const char *)e.id.data;
                t->first[t->count].length = e.id.length;
            }
            ++t->count;
        }
    }
}

/* "`font-weight` is an option of `\\block`, `\\format` and `\\style`", at most three named. */
static litryn_result put_takers(litryn_spelling *out, const char *option,
                                const litryn_built_in_command *owner,
                                const litryn_publishing *graph)
{
    takers t = {0};
    find_built_in(option, owner, &t);
    find_declared(option, graph, &t);
    bool spelled = !t.count || (puts_text(out, "`") && puts_text(out, option) &&
                                puts_text(out, "` is an option of "));
    for (size_t i = 0; i < t.count && i < 3; ++i)
    {
        const char *library = t.first[i].library;
        spelled = spelled &&
                  puts_text(out, i == 0                             ? ""
                                 : i + 1 == t.count && t.count <= 3 ? " and "
                                                                    : ", ") &&
                  puts_text(out, "`\\") &&
                  (!library || (puts_text(out, library) && puts_text(out, "."))) &&
                  put(out, t.first[i].name, t.first[i].length) && puts_text(out, "`");
    }
    spelled = spelled && (t.count <= 3 || puts_text(out, " and others"));
    return spelled ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
}

/* What the value at a caret may be, `*property` the option of it as it is written; of a part no
 * record there has, what the whole of it may be. */
static const litryn_value_row *row_at(litryn_language_caret *c, const char **property)
{
    *property = c->option.bytes;
    const litryn_value_row *row =
        c->option.length ? litryn_language_value_at(c->command, c->option.bytes) : NULL;
    if (!row && c->option.length)
    {
        litryn_spelling_cut(&c->option, strcspn(c->option.bytes, "."));
        *property = c->option.bytes;
        row = litryn_language_value_at(c->command, c->option.bytes);
    }
    return row;
}

/* Where commands of `kind` belong, by what the bodies hold (LANGUAGE §12 "Bodies"): at the root,
 * on a page, in a text; else in the body of each command that holds them, or in none, as values.
 * With `outside` a text is told by a command that has one. */
static bool put_places(litryn_spelling *out, unsigned kind, bool outside)
{
    /* What a text may hold wherever it is, what its words may, and a title's. */
    const unsigned text = kind & litryn_command_root().text;
    const unsigned words = text & (unsigned)LITRYN_HOLDS_LINES;
    const unsigned title = text & (unsigned)LITRYN_HOLDS_TITLE;

    const struct
    {
        bool there;
        const char *said;
    } places[] = {
        {(kind & (unsigned)LITRYN_HOLDS_ROOT) != 0, "at the file's root"},
        {(kind & (unsigned)LITRYN_HOLDS_OBJECTS) != 0, "on a page"},
        {title != 0, "in a text"},
        {words && !title, "in a paragraph of a text"},
        {text && !words, "between the paragraphs of a text"},
        {!text && (kind & (unsigned)LITRYN_HOLDS_LINES), "in the text of an `\\artwork`"},
    };

    size_t count = 0;
    bool spelled = true;
    for (size_t i = 0; i < sizeof(places) / sizeof(*places); ++i)
    {
        spelled = spelled && (!places[i].there || (puts_text(out, count ? " or " : "") &&
                                                   puts_text(out, places[i].said)));
        count += places[i].there;
    }
    if (count)
    {
        return spelled && (!text || !outside || puts_text(out, " such as `\\paginate`"));
    }
    const litryn_built_in_command *command;
    for (size_t i = 0; (command = litryn_command_at(i)); ++i)
    {
        if ((unsigned)command->holds & kind)
        {
            spelled = spelled && puts_text(out, count++ ? "` or `\\" : "in `\\") &&
                      puts_text(out, command->name);
        }
    }
    return spelled && puts_text(out, count ? "`" : "in a command's parentheses, as a value");
}

/* Where the command called at `start` belongs, and what holds none of its kind there: "`\\frame`
 * belongs on a page, not in `\\paginate`". Nothing for one that may stand there. */
static litryn_result put_belongs(const litryn_language_view *view, size_t start,
                                 litryn_spelling *out)
{
    litryn_language_place place;
    litryn_language_command command = {0};
    litryn_command_place standing = {0};
    const litryn_language_call *refuser = NULL;
    litryn_result r =
        litryn_language_place_at(view->allocator, view->source, view->syntax, start + 1, &place);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = place.spot == LITRYN_LANGUAGE_COMMAND
            ? litryn_language_command_named(view, place.word, &command)
            : r;
    const unsigned kind = command.built_in   ? (unsigned)command.built_in->stands
                          : command.declared ? (unsigned)command.declared->stands
                                             : 0;
    r = r == LITRYN_OK ? litryn_language_standing(view, &place, false, &standing) : r;
    r = r == LITRYN_OK ? litryn_language_refuser(view, &place, kind, &refuser) : r;
    if (r == LITRYN_OK && kind && !(standing.stands & kind))
    {
        bool spelled = puts_text(out, "`\\");
        r = spelled ? litryn_language_spell(view->source, place.word, out) : r;
        spelled = spelled && r == LITRYN_OK && puts_text(out, "` belongs ") &&
                  put_places(out, kind, !place.around.length);
        if (spelled && refuser && refuser->name.length)
        {
            spelled = puts_text(out, ", not in `\\");
            r = spelled ? litryn_language_spell(view->source, refuser->name, out) : r;
            spelled = spelled && r == LITRYN_OK && puts_text(out, "`");
        }
        else if (spelled && (refuser || !place.around.length))
        {
            spelled = puts_text(out, !refuser          ? ", not at the file's root"
                                     : refuser->script ? ", not in a text raised or lowered"
                                                       : ", not in a header or a footer");
        }
        r = r == LITRYN_OK && !spelled ? LITRYN_ERROR_OUT_OF_MEMORY : r;
    }
    litryn_language_place_release(&place);
    return r;
}

litryn_result litryn_problem_note(const litryn_language_view *view, const litryn_publishing *graph,
                                  unsigned code, size_t start,
                                  const struct litryn_value_row *option, litryn_spelling *out)
{
    const unsigned hint = code - LITRYN_PUBLISHING_HINT_PROBLEM_BASE;
    const bool unknown = hint == LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION;
    const bool valued =
        hint == LITRYN_PUBLISHING_HINT_VALUE_KIND || hint == LITRYN_PUBLISHING_HINT_VALUE_CONTEXT;
    if (option)
    {
        return put_takes(out, option->property, option);
    }
    const bool misplaced =
        hint == LITRYN_PUBLISHING_HINT_COMMAND_PLACE || hint == LITRYN_PUBLISHING_HINT_MISPLACED;
    if ((!unknown && !valued && !misplaced) || !view->syntax ||
        start >= litryn_source_length(view->source))
    {
        return LITRYN_OK;
    }
    if (misplaced)
    {
        return put_belongs(view, start, out);
    }
    litryn_language_caret c;
    const char *property = NULL;
    litryn_result r = litryn_language_caret_at(view, start + 1, &c);
    if (r == LITRYN_OK && valued && c.labelled)
    {
        /* The value is a record, whose first name stands there: its option is read before it. */
        litryn_language_caret_release(&c);
        r = litryn_language_caret_at(view, start, &c);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_value_row *row = valued && !c.labelled ? row_at(&c, &property) : NULL;
    if (row)
    {
        r = put_takes(out, property, row);
    }
    else if (unknown && c.labelled && !c.place.option.length)
    {
        r = put_takers(out, c.option.bytes, c.command.built_in, graph);
    }
    litryn_language_caret_release(&c);
    return r;
}

/* The character Windows-1252, whose first half is Latin-1's, gives `byte` (0x80 and above), in
 * UTF-8: its byte count, 0 for one it leaves undefined. */
static size_t windows_1252(unsigned char byte, unsigned char out[4])
{
    static const unsigned short high[32] = {
        0x20ac, 0,      0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
        0x2039, 0x0152, 0,      0x017d, 0,      0,      0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
        0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0,      0x017e, 0x0178};
    const litryn_u32 scalar = byte < 0xa0u ? high[byte - 0x80u] : byte;
    return scalar ? litryn_utf8_encode_scalar(scalar, out) : 0;
}

/* What the bytes at `run`, which are no text, read as when the file was saved as Latin-1 or
 * Windows-1252: "did you mean `é`?"; nothing when a byte reads as nothing there. A control
 * character U+0080 to U+009F is one of its bytes read as Latin-1 and saved as UTF-8 since. */
static litryn_result put_latin(const litryn_language_view *view, litryn_language_bytes run,
                               litryn_spelling *out)
{
    litryn_spelling written;
    litryn_spelling_init(&written, view->allocator);
    const litryn_result r = litryn_language_spell(view->source, run, &written);
    const unsigned char *bytes = (const unsigned char *)written.bytes;
    bool reads = r == LITRYN_OK && run.length;
    bool spelled = puts_text(out, "did you mean `");
    for (size_t i = 0; reads && i < run.length; ++i)
    {
        unsigned char utf8[4];
        i += litryn_utf8_scalar_at(bytes + i, run.length - i) == 2;
        const size_t n = bytes[i] >= 0x80u ? windows_1252(bytes[i], utf8) : 0;
        reads = n != 0;
        spelled = spelled && put(out, utf8, n);
    }
    spelled = spelled && puts_text(out, "`?");
    litryn_spelling_destroy(&written);
    if (!reads)
    {
        litryn_spelling_cut(out, 0);
    }
    return r != LITRYN_OK ? r : spelled ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
}

static litryn_result put_meant(const litryn_language_view *view, unsigned code, size_t start,
                               litryn_spelling *out)
{
    litryn_language_meant meant;
    const litryn_result r = litryn_language_meant_at(view, code, start, &meant);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t count = 0;
    const litryn_close_found *found = litryn_close_name_found(&meant.search, &count);
    const bool spelled =
        !count || (puts_text(out, meant.called ? "did you mean `\\" : "did you mean `") &&
                   put(out, found->name, found->length) && puts_text(out, "`?"));
    litryn_language_meant_release(&meant);
    return spelled ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
}

/* What a library can name, its own declarations alone, read when it is asked for. */
typedef struct library_scope
{
    litryn_allocator allocator;
    litryn_library_view of; /* Its `graph` is that whose commands the text can use. */
    litryn_language_scope names;
} library_scope;

static litryn_result library_names(void *user, const litryn_language_scope **out)
{
    library_scope *l = user;
    litryn_language_names names = {0};
    litryn_result r = LITRYN_OK;
    if (l->of.graph && !l->names.lists[LITRYN_LANGUAGE_WHOLE].all.element_size)
    {
        r = litryn_language_names_make(l->allocator, l->of.source, l->of.source_id, l->of.authored,
                                       l->of.graph, &names);
        if (r == LITRYN_OK)
        {
            litryn_language_scope_read(&l->names, &names, true);
        }
    }
    *out = &l->names;
    return r;
}

/* The text whose bytes `origin` names, the document's own, a file's it includes or a library's, as
 * an answer about it is read, `library` for its names if it is that; false for none. */
static bool text_of(const litryn_problem_words *w, litryn_authored_origin origin,
                    library_scope *library, litryn_language_view *out)
{
    const litryn_library_include *file = litryn_library_book_file(w->book, origin);
    const litryn_library_view of =
        file ? litryn_library_module_view(file->module)
             : (litryn_library_view){.source = w->source, .syntax = w->syntax};
    *library = (library_scope){.allocator = w->allocator, .of = of};
    library->of.graph = file && file->used ? of.graph : w->graph;
    *out = (litryn_language_view){
        .allocator = w->allocator, .source = of.source, .syntax = of.syntax, .host = w->host};
    if (file && file->used)
    {
        out->host = (litryn_language_host){.user = library, .names = library_names};
    }
    return of.source && of.syntax && (file || !origin.source_entry) &&
           origin.start < litryn_source_length(of.source) &&
           origin.length <= litryn_source_length(of.source) - origin.start;
}

/* The complete diagnostic. A host limited to opening results has its own advice for an
 * unrun call. Otherwise hold `text` followed by its note, falling back to `text` alone. */
static const char *noted(litryn_problem_words *w, unsigned code, const char *text,
                         const char *beside)
{
    if (w->unrun_lua &&
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_LUA_TRUST)
    {
        return w->unrun_lua;
    }
    litryn_spelling whole;
    text = text ? text : "";
    if (!beside[0])
    {
        return text;
    }
    litryn_spelling_init(&whole, w->allocator);
    const bool spelled =
        puts_text(&whole, text) && puts_text(&whole, "; ") && puts_text(&whole, beside);
    const char *said = held(w, &whole, spelled);
    return said ? said : text;
}

/* What the place of the problem `code` at `origin` adds to its text (litryn_problem_beside), which
 * tells `option` itself. */
static const char *beside_at(litryn_problem_words *w, unsigned code, litryn_authored_origin origin,
                             const litryn_value_row *option)
{
    const bool no_text =
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MALFORMED_TEXT;
    litryn_language_view view;
    library_scope library;
    litryn_spelling said;
    litryn_spelling_init(&said, w->allocator);
    litryn_result r = LITRYN_OK;
    const bool placed = text_of(w, origin, &library, &view);
    if (placed && !option)
    {
        r = no_text ? put_latin(&view, (litryn_language_bytes){origin.start, origin.length}, &said)
                    : put_meant(&view, code, origin.start, &said);
    }
    r = r == LITRYN_OK && !said.length && (placed || option)
            ? litryn_problem_note(&view, library.of.graph, code, origin.start, option, &said)
            : r;
    litryn_language_scope_destroy(&library.names);
    const char *beside = held(w, &said, r == LITRYN_OK);
    return beside ? beside : "";
}

/* What the problem `code` at `origin` says, whose own text is `text`: held in `texts`, or that. */
static const char *problem_said(litryn_problem_words *w, unsigned code, const char *text,
                                litryn_authored_origin origin)
{
    return noted(w, code, text, beside_at(w, code, origin, NULL));
}

const char *litryn_problem_hint_said(litryn_problem_words *w, litryn_publishing_hint hint,
                                     litryn_authored_origin origin)
{
    return problem_said(w, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint,
                        litryn_publishing_hint_message(hint), origin);
}

const char *litryn_problem_syntax_said(litryn_syntax_diagnostic_code code)
{
    const char *text = litryn_problem_text((unsigned)code);
    return text ? text : litryn_syntax_diagnostic_name(code);
}

/* The text of `p` and in brackets what it is about, held; that text alone without memory. */
static const char *named_said(litryn_problem_words *w, const litryn_document_problem *p,
                              const char *text)
{
    char ppi[32] = "";
    litryn_spelling named;
    litryn_spelling_init(&named, w->allocator);
    if (p->ppi)
    {
        (void)snprintf(ppi, sizeof(ppi), ", %u ppi", (unsigned)p->ppi);
    }
    const bool spelled = puts_text(&named, text) && puts_text(&named, " (") &&
                         puts_text(&named, p->origin.start == SIZE_MAX ? "a figure's " : "") &&
                         puts_text(&named, p->label) && puts_text(&named, ppi) &&
                         puts_text(&named, ")");
    const char *whole = held(w, &named, spelled);
    return whole ? whole : text;
}

/* Whether one of a list is of the syntax, whose problems say what they are alone. */
static bool of_syntax(const litryn_document_problem *p)
{
    return (p->finder == LITRYN_PROBLEM_OF_FILE || p->finder == LITRYN_PROBLEM_WRITTEN) &&
           p->code < LITRYN_PUBLISHING_HINT_PROBLEM_BASE;
}

bool litryn_problem_placed(const litryn_document_problem *p)
{
    return !of_syntax(p) && p->finder != LITRYN_PROBLEM_WARNED && !p->option &&
           p->origin.start != SIZE_MAX;
}

const char *litryn_problem_beside(litryn_problem_words *w, const litryn_document_problem *p)
{
    return p->finder == LITRYN_PROBLEM_WARNED ? "" : beside_at(w, p->code, p->origin, p->option);
}

const char *litryn_problem_said(litryn_problem_words *w, const litryn_document_problem *p,
                                const char *beside)
{
    if (of_syntax(p))
    {
        return litryn_problem_syntax_said((litryn_syntax_diagnostic_code)p->code);
    }
    const char *text = litryn_problem_text(p->code);
    text = p->label[0] ? named_said(w, p, text) : text;
    return noted(w, p->code, text, beside ? beside : litryn_problem_beside(w, p));
}

/* What a declaration names a file as. */
static const char *file_kind(const litryn_publishing_dependency *d)
{
    return d->include ? "included file" : d->asset ? "file" : "library";
}

/* What `format` spells, whole, however long, held; "" when it cannot be. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static const char *heldf(litryn_problem_words *w, const char *format, ...)
{
    va_list measured;
    va_list arguments;
    va_start(arguments, format);
    va_copy(measured, arguments);
    const int length = vsnprintf(NULL, 0, format, measured);
    va_end(measured);
    char *text = NULL;
    if (length > 0 && litryn_held_text_make(w->texts, (size_t)length, &text) == LITRYN_OK)
    {
        (void)vsnprintf(text, (size_t)length + 1, format, arguments);
    }
    else if (length)
    {
        w->lost = true;
    }
    va_end(arguments);
    return text ? text : "";
}

const char *litryn_problem_identified(litryn_problem_words *w, litryn_authored_origin origin,
                                      const char *message)
{
    litryn_language_view view;
    library_scope library;
    if (!text_of(w, origin, &library, &view))
    {
        return message;
    }
    /* Only the syntax and the built-in subjects are needed. Do not query the document's
     * declarations again while reporting a failed compile. */
    view.host = (litryn_language_host){0};
    litryn_language_caret c;
    if (litryn_language_caret_at(&view, origin.start + 1, &c) != LITRYN_OK)
    {
        w->lost = true;
        return message;
    }
    const litryn_language_bytes name =
        c.place.spot == LITRYN_LANGUAGE_COMMAND ? c.place.word : c.place.call.name;
    if (name.length)
    {
        litryn_spelling call;
        litryn_spelling_init(&call, w->allocator);
        if (!puts_text(&call, "\\") || litryn_language_spell(view.source, name, &call) != LITRYN_OK)
        {
            w->lost = true;
        }
        else if (c.option.length)
        {
            message = heldf(w, "%s [%s, option %s]", message, call.bytes, c.option.bytes);
        }
        else if (!strstr(message, call.bytes))
        {
            message = heldf(w, "%s [%s]", message, call.bytes);
        }
        litryn_spelling_destroy(&call);
    }
    litryn_language_caret_release(&c);
    return message;
}

/* The code of a problem that `hint` names, and of one it does not. */
static unsigned hint_code(litryn_publishing_hint hint, unsigned otherwise)
{
    return hint == LITRYN_PUBLISHING_HINT_NONE
               ? otherwise
               : LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint;
}

/* What stops an included file, in its own bytes: its first syntax problem, else what the book finds
 * wrong with an \\include there. */
static litryn_problem_refusal included_said(litryn_problem_words *w,
                                            const litryn_publishing_dependency *d,
                                            litryn_publishing_hint hint)
{
    litryn_problem_refusal said = {
        .code = hint_code(hint, hint_code(LITRYN_PUBLISHING_HINT_LIBRARY_PATH, 0)),
        .text = d->message,
        .origin = {.start = SIZE_MAX},
        .start = d->start,
        .length = d->length,
        .line = d->line,
        .column = d->column};
    const litryn_library_module *module = litryn_library_bank_find(w->libraries, d->path);
    litryn_syntax_diagnostic first;
    if (module && litryn_syntax_tree_diagnostic(litryn_library_module_view(module).syntax, 0,
                                                &first) == LITRYN_OK)
    {
        said.code = (unsigned)first.code;
        said.text = litryn_problem_syntax_said(first.code);
    }
    if (d->chain && d->chain[0])
    {
        /* A cycle names its files: "a.litryn > b.litryn > a.litryn". */
        said.text = heldf(w, "%s (%s)", said.text, d->chain);
    }
    if (litryn_held_text_copy(w->texts, d->path, &said.file) != LITRYN_OK)
    {
        w->lost = true;
        said.file = "";
    }
    return said;
}

litryn_problem_refusal litryn_problem_graph_said(litryn_problem_words *w,
                                                 const litryn_publishing_dependency *file,
                                                 litryn_publishing_hint hint,
                                                 litryn_authored_origin origin, bool searched)
{
    const unsigned unnamed = 1000u + LITRYN_LIVE_FRONTEND;
    if (!file)
    {
        return (litryn_problem_refusal){.code = hint_code(hint, unnamed),
                                        .text = hint == LITRYN_PUBLISHING_HINT_NONE
                                                    ? litryn_problem_text(unnamed)
                                                    : litryn_problem_hint_said(w, hint, origin),
                                        .origin = origin};
    }
    const char *text = NULL;
    switch (file->kind)
    {
        case LITRYN_PUBLISHING_DEPENDENCY_INCLUDED:
            return included_said(w, file, hint);
        case LITRYN_PUBLISHING_DEPENDENCY_LIBRARY:
            /* It stands in the library's own bytes, and stops the \\use naming that. */
            hint = LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED;
            text = heldf(w, "library %s:%zu:%zu: %s", file->path, file->line, file->column,
                         file->message);
            break;
        case LITRYN_PUBLISHING_DEPENDENCY_PATH:
            hint = LITRYN_PUBLISHING_HINT_LIBRARY_PATH;
            text = litryn_publishing_hint_message(hint);
            break;
        case LITRYN_PUBLISHING_DEPENDENCY_PIN:
            hint = LITRYN_PUBLISHING_HINT_FILE_PIN;
            text = heldf(w, "%s %s: %s", file->asset ? "file" : "library", file->path,
                         litryn_publishing_hint_message(hint));
            break;
        default:
            hint = LITRYN_PUBLISHING_HINT_FILE_MISSING;
            text = searched ? heldf(w,
                                    "missing %s: cannot read %s inside the project without "
                                    "following a symbolic link",
                                    file_kind(file), file->path)
                            : heldf(w, "missing %s: %s", file_kind(file), file->path);
            break;
    }
    return (litryn_problem_refusal){.code = hint_code(hint, 0), .text = text, .origin = origin};
}

/* What the evaluation said, each control character a space; "" for nothing. */
static const char *diagnostic_said(litryn_problem_words *w, const litryn_document_report *d)
{
    const size_t length = d->runtime.diagnostic_length;
    char *made = NULL;
    if (!length || litryn_held_text_make(w->texts, length, &made) != LITRYN_OK)
    {
        w->lost |= length != 0;
        return "";
    }
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = d->diagnostic[i];
        made[i] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
    }
    return made;
}

static const char *limit_name(litryn_document_limit limit)
{
    static const char *const names[] = {"unspecified", "storage",       "payload",
                                        "instruction", "native",        "table",
                                        "binding",     "content graph", "content flow"};
    return (size_t)limit < sizeof(names) / sizeof(names[0]) ? names[limit] : "unspecified";
}

litryn_problem_refusal litryn_problem_evaluation_said(litryn_problem_words *w,
                                                      const litryn_document_report *report,
                                                      const char *library)
{
    const unsigned refused = 1000u + LITRYN_LIVE_EVALUATION;
    /* A refusal with no more exact cause says what the editor says at the same phase, at the call
     * that led there. */
    litryn_problem_refusal said = {.code = refused,
                                   .text = litryn_problem_text(refused),
                                   .origin = report->route_count
                                                 ? report->route[0].whole
                                                 : (litryn_authored_origin){.start = SIZE_MAX}};
    /* Its own text, with the close name a problem naming nothing suggests; a library's stands in
     * bytes that are not the document's. */
    const char *text = diagnostic_said(w, report);
    const litryn_problem_refusal located = {
        .code = hint_code(report->hint, refused), .text = text, .origin = report->origin};
    bool placed = report->has_origin;
    switch (report->outcome)
    {
        case LITRYN_DOCUMENT_SETUP:
            if (library)
            {
                said.text = heldf(w, "library %s Lua setup refused: %s", library, text);
                return said;
            }
            said.origin = report->assembly.setup_origin;
            said.text = heldf(w, "Lua setup refused: %s", text);
            return said;
        case LITRYN_DOCUMENT_MANIFEST:
            /* A \\command declaration refused before Lua runs, at its part in error. */
            placed = true;
            break;
        case LITRYN_DOCUMENT_ASSEMBLY:
            said.origin = report->assembly.outcome == LITRYN_ASSEMBLY_MULTIPLE_SETUP
                              ? report->assembly.second_setup_origin
                              : said.origin;
            break;
        case LITRYN_DOCUMENT_REALIZATION:
            break;
        case LITRYN_DOCUMENT_LIMIT:
            said.text = heldf(w, "evaluation exhausted its %s limit", limit_name(report->limit));
            return said;
        case LITRYN_DOCUMENT_COMPOSITION:
            said.origin = report->composition.origin;
            if (placed)
            {
                /* A value its option refuses says that problem's text, as a \\block's does. */
                said.code = located.code;
                said.text = litryn_problem_text(located.code);
                said.text = report->library ? said.text
                                            : problem_said(w, said.code, said.text, report->origin);
            }
            return said;
        case LITRYN_DOCUMENT_CONTEXT:
        case LITRYN_DOCUMENT_EVALUATED:
        default:
            return said;
    }
    if (placed)
    {
        said = located;
        said.text = report->library ? text : problem_said(w, said.code, text, report->origin);
    }
    return said;
}
