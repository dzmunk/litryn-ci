#include "problem_words.h"
#include "live_session.h"
#include "math_parse.h"
#include "problem_text.h"
#include "scope_names.h"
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

/* Offers one name, held when it is the closest so far: `name` may be read from what is freed
 * before the search ends. One that cannot be held is offered no more. */
static void offer_kept(litryn_problem_words *w, litryn_close_name *search, const char *name,
                       size_t length)
{
    const char *before = search->found;
    litryn_close_name_offer(search, name, length);
    if (search->found != before &&
        litryn_held_text_hold(w->texts, name, length, &search->found) != LITRYN_OK)
    {
        search->found = NULL;
        search->found_length = 0;
        w->lost = true;
    }
}

/* One walk of the declared commands: offers each one's name, or the inputs of `owner`, or names
 * each that takes the option `option`. */
typedef struct declared_walk
{
    litryn_close_name *search;
    const unsigned char *owner, *option;
    size_t owner_length, option_length;
    /* The takers of `option`: how many, the first three by name, held. */
    size_t takers;
    const char *taker[3];
} declared_walk;

static bool same_bytes(const unsigned char *a, size_t n, const void *b, size_t m)
{
    return n == m && !memcmp(a, b, n);
}

/* The declared command spelled `name`, whose signature is `signature`. */
static void walk_command(litryn_problem_words *w, declared_walk *walk, const char *name,
                         size_t length, const litryn_command_signature *signature)
{
    if (!walk->owner && !walk->option)
    {
        offer_kept(w, walk->search, name, length);
        return;
    }
    if (walk->owner && !same_bytes(walk->owner, walk->owner_length, name, length))
    {
        return;
    }
    /* Its inputs; the body a call attaches is no option. */
    for (size_t k = 0; k < litryn_command_signature_count(signature); ++k)
    {
        litryn_command_field field;
        if (litryn_command_signature_field(signature, k, &field) != LITRYN_OK || field.ordered)
        {
            continue;
        }
        if (walk->owner)
        {
            offer_kept(w, walk->search, (const char *)field.name.data, field.name.length);
        }
        else if (same_bytes(walk->option, walk->option_length, field.name.data, field.name.length))
        {
            if (walk->takers < 3 && litryn_held_text_hold(w->texts, name, length,
                                                          &walk->taker[walk->takers]) != LITRYN_OK)
            {
                w->lost = true;
                walk->taker[walk->takers] = "";
            }
            ++walk->takers;
            return;
        }
    }
}

/* Walks the commands `\command` declares in `manifest`, each spelled `qualifier.name` for a used
 * library's. */
static void walk_manifest(litryn_problem_words *w, declared_walk *walk,
                          const litryn_command_manifest *manifest, const char *qualifier)
{
    /* Each name spelled whole, of any length. */
    litryn_spelling name;
    litryn_spelling_init(&name, w->allocator);
    for (size_t i = 0; manifest && i < litryn_command_manifest_count(manifest); ++i)
    {
        litryn_command_manifest_entry entry;
        if (litryn_command_manifest_entry_at(manifest, i, &entry) != LITRYN_OK)
        {
            continue;
        }
        litryn_spelling_cut(&name, 0);
        if ((qualifier && qualifier[0] && !(puts_text(&name, qualifier) && put(&name, ".", 1))) ||
            !put(&name, entry.id.data, entry.id.length))
        {
            w->lost = true;
            break;
        }
        if (name.length)
        {
            walk_command(w, walk, name.bytes, name.length, entry.signature);
        }
    }
    litryn_spelling_destroy(&name);
}

/* Reads the commands the document and the libraries it uses declare, as the editor's command
 * schema lists them. */
static void read_commands(litryn_problem_words *w)
{
    const litryn_command_manifest_limits limits = {.commands = SIZE_MAX,
                                                   .schema = {.fields = 1024,
                                                              .bytes = 1048576,
                                                              .visits = 1048576,
                                                              .depth = 1024,
                                                              .storage_bytes = 4194304}};
    litryn_command_manifest_report report = {0};
    const bool read = w->source && w->authored;
    litryn_result r = read ? litryn_command_manifest_collect(w->allocator, w->source, w->id,
                                                             w->authored, limits, &report)
                           : LITRYN_OK;
    w->commands = r == LITRYN_OK ? report.result : NULL;
    w->lost |= r == LITRYN_ERROR_OUT_OF_MEMORY;
    litryn_held_text_init(&w->use_names, w->allocator);
    r = read ? litryn_library_declared_uses(w->allocator, w->source, w->id, w->authored,
                                            w->libraries, &w->uses, &w->use_names)
             : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&w->uses);
        w->lost |= r == LITRYN_ERROR_OUT_OF_MEMORY;
    }
    w->commands_read = true;
}

static void walk_declared(litryn_problem_words *w, declared_walk *walk)
{
    if (!w->commands_read)
    {
        read_commands(w);
    }
    walk_manifest(w, walk, w->commands, NULL);
    const litryn_library_use *use = w->uses.data;
    for (size_t i = 0; i < w->uses.length; ++i)
    {
        if (use[i].status == LITRYN_LIBRARY_USE_READY && use[i].library[0])
        {
            walk_manifest(w, walk, litryn_library_module_view(use[i].module).manifest,
                          use[i].library);
        }
    }
}

bool litryn_problem_words_lua(litryn_problem_words *w)
{
    if (!w->commands_read)
    {
        read_commands(w);
    }
    bool lua = litryn_command_manifest_has_lua(w->commands);
    const litryn_library_use *use = w->uses.data;
    for (size_t i = 0; i < w->uses.length && !lua; ++i)
    {
        lua = use[i].module &&
              litryn_command_manifest_has_lua(litryn_library_module_view(use[i].module).manifest);
    }
    return lua;
}

void litryn_problem_words_forget(litryn_problem_words *w)
{
    if (!w->commands_read)
    {
        return;
    }
    litryn_command_manifest_destroy(w->commands);
    w->commands = NULL;
    litryn_vector_destroy(&w->uses);
    litryn_held_text_destroy(&w->use_names);
    w->commands_read = false;
}

/* Which commands other than the one it is written on take the option bytes[from, to), held:
 * "`font-weight` is an option of `\block`, `\format` and `\style`", built-in ones in byte
 * order, then declared ones, at most three named; NULL for none. */
static const char *option_takers(litryn_problem_words *w, const unsigned char *bytes, size_t from,
                                 size_t to, const unsigned char *owner, size_t owner_length)
{
    const char *built_in[3];
    const size_t built_ins =
        litryn_scope_option_takers(bytes + from, to - from, owner, owner_length, built_in, 3);
    declared_walk walk = {.option = bytes + from, .option_length = to - from};
    walk_declared(w, &walk);
    const size_t count = built_ins + walk.takers;
    if (!count)
    {
        return NULL;
    }
    litryn_spelling note;
    litryn_spelling_init(&note, w->allocator);
    bool spelled = put(&note, "`", 1) && put(&note, bytes + from, to - from) &&
                   puts_text(&note, "` is an option of ");
    for (size_t i = 0; i < count && i < 3; ++i)
    {
        spelled = spelled &&
                  puts_text(&note, i == 0                         ? ""
                                   : i + 1 == count && count <= 3 ? " and "
                                                                  : ", ") &&
                  puts_text(&note, "`\\") &&
                  puts_text(&note, i < built_ins ? built_in[i] : walk.taker[i - built_ins]) &&
                  put(&note, "`", 1);
    }
    spelled = spelled && (count <= 3 || puts_text(&note, " and others"));
    return held(w, &note, spelled);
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

/* What bytes[from, to), which are no text, read as when the file was saved as Latin-1 or
 * Windows-1252, held: "did you mean `é`?"; NULL when a byte reads as nothing there. A control
 * character U+0080 to U+009F is one of its bytes read as Latin-1 and saved as UTF-8 since. */
static const char *no_text_note(litryn_problem_words *w, const unsigned char *bytes, size_t from,
                                size_t to)
{
    litryn_spelling note;
    litryn_spelling_init(&note, w->allocator);
    bool spelled = puts_text(&note, "did you mean `");
    bool reads = from < to;
    for (size_t i = from; reads && i < to; ++i)
    {
        unsigned char utf8[4];
        i += litryn_utf8_scalar_at(bytes + i, to - i) == 2;
        const size_t n = bytes[i] >= 0x80u ? windows_1252(bytes[i], utf8) : 0;
        reads = n != 0;
        spelled = spelled && put(&note, utf8, n);
    }
    if (!reads)
    {
        litryn_spelling_destroy(&note);
        return NULL;
    }
    spelled = spelled && puts_text(&note, "`?");
    return held(w, &note, spelled);
}

/* The bytes of the file that holds `origin`, INPUT's or an included file's own, whose copy is
 * `*copy` of `*copied` bytes for the caller to give back. False when they cannot be read. */
static bool origin_bytes(litryn_problem_words *w, const litryn_library_include *file,
                         const unsigned char **bytes, size_t *length, unsigned char **copy,
                         size_t *copied)
{
    *bytes = w->bytes;
    *length = w->length;
    if (!file)
    {
        return true;
    }
    const litryn_source *source = litryn_library_module_view(file->module).source;
    *length = litryn_source_length(source);
    if (!*length || litryn_allocate(w->allocator, *length, 1, (void **)copy) != LITRYN_OK)
    {
        w->lost |= *length != 0;
        return false;
    }
    *copied = *length;
    if (litryn_source_copy(source, litryn_source_revision(source), 0, *length, *copy) != LITRYN_OK)
    {
        *length = 0;
    }
    *bytes = *copy;
    return true;
}

/* The closest name in scope to bytes[from, to), written where a name of `kind` names nothing, held
 * (or static); NULL for none, *note then which commands take the option it is. */
static const char *close_name(litryn_problem_words *w, litryn_scope_kind kind,
                              const unsigned char *bytes, size_t length, size_t start, size_t from,
                              size_t to, const char **note)
{
    if (kind == LITRYN_SCOPE_MATH)
    {
        return litryn_math_close_name(bytes + from, to - from);
    }
    litryn_close_name search;
    if (litryn_close_name_start(&search, w->allocator, bytes + from, to - from) != LITRYN_OK)
    {
        w->lost = true;
    }
    litryn_scope_offer(&search, kind, bytes, length, start);
    size_t owner = 0;
    size_t owner_end = 0;
    const bool owned = kind == LITRYN_SCOPE_OPTION &&
                       litryn_scope_option_owner(bytes, length, start, &owner, &owner_end);
    if (kind == LITRYN_SCOPE_COMMAND || owned)
    {
        declared_walk walk = {.search = &search,
                              .owner = owned ? bytes + owner : NULL,
                              .owner_length = owner_end - owner};
        walk_declared(w, &walk);
    }
    size_t found_length = 0;
    const char *found = litryn_close_name_found(&search, &found_length);
    /* It may stand in a copy given back before it is said. */
    if (found && litryn_held_text_hold(w->texts, found, found_length, &found) != LITRYN_OK)
    {
        w->lost = true;
        found = NULL;
    }
    if (!found && owned)
    {
        *note = option_takers(w, bytes, from, to, bytes + owner, owner_end - owner);
    }
    litryn_close_name_finish(&search);
    return found;
}

/* `text`, then `note`, held; `text` itself without memory for them. */
static const char *noted(litryn_problem_words *w, const char *text, const char *note)
{
    litryn_spelling whole;
    litryn_spelling_init(&whole, w->allocator);
    const bool spelled =
        puts_text(&whole, text) && puts_text(&whole, "; ") && puts_text(&whole, note);
    const char *said = held(w, &whole, spelled);
    return said ? said : text;
}

/* What the problem `code` at `origin` says, whose own text is `text` (NULL: none): held in
 * `texts`, or `text` itself. */
static const char *problem_said(litryn_problem_words *w, unsigned code, const char *text,
                                litryn_authored_origin origin)
{
    text = text ? text : "";
    litryn_scope_kind kind = litryn_scope_kind_of(code);
    const bool no_text =
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MALFORMED_TEXT;
    /* A value its option refuses says what the option takes. */
    const bool valued =
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_KIND ||
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_CONTEXT;
    const litryn_library_include *file = litryn_library_book_file(w->book, origin);
    if ((kind == LITRYN_SCOPE_NONE && !no_text && !valued) || origin.start == SIZE_MAX ||
        (!file && origin.source_entry != 0))
    {
        return text;
    }
    const unsigned char *bytes = NULL;
    size_t length = 0;
    unsigned char *copy = NULL;
    size_t copied = 0;
    if (!origin_bytes(w, file, &bytes, &length, &copy, &copied))
    {
        return text;
    }
    /* A call in a value to no command (`color: \tnit(black, 50%)`) names a command. */
    if (kind == LITRYN_SCOPE_PAINT && origin.start < length && bytes[origin.start] == '\\')
    {
        kind = LITRYN_SCOPE_COMMAND;
    }
    size_t from = 0;
    size_t to = 0;
    const char *found = NULL;
    const char *note = NULL;
    if (no_text && origin.start < length && origin.length <= length - origin.start)
    {
        note = no_text_note(w, bytes, origin.start, origin.start + origin.length);
    }
    else if (litryn_scope_written(kind, bytes, length, origin.start, &from, &to))
    {
        found = close_name(w, kind, bytes, length, origin.start, from, to, &note);
    }
    /* What a value matrix row's Expected says: the matrix's own text. */
    char takes[LITRYN_SCOPE_NOTE_BYTES];
    if (valued && !found && !note &&
        litryn_scope_option_takes(bytes, length, origin.start, takes, sizeof(takes)))
    {
        note = takes;
    }
    if (copy)
    {
        litryn_deallocate(w->allocator, copy, copied, 1);
    }
    if (!found)
    {
        return note && note[0] ? noted(w, text, note) : text;
    }
    const bool called = kind == LITRYN_SCOPE_COMMAND || kind == LITRYN_SCOPE_MATH;
    litryn_spelling meant;
    litryn_spelling_init(&meant, w->allocator);
    const bool spelled = puts_text(&meant, called ? "did you mean `\\" : "did you mean `") &&
                         puts_text(&meant, found) && puts_text(&meant, "`?");
    note = held(w, &meant, spelled);
    return note ? noted(w, text, note) : text;
}

const char *litryn_problem_hint_said(litryn_problem_words *w, litryn_publishing_hint hint,
                                     litryn_authored_origin origin,
                                     const struct litryn_value_row *option)
{
    const char *text = litryn_publishing_hint_message(hint);
    if (option)
    {
        char takes[LITRYN_SCOPE_NOTE_BYTES];
        litryn_scope_row_takes(option, takes, sizeof(takes));
        return noted(w, text, takes);
    }
    return problem_said(w, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint, text, origin);
}

const char *litryn_problem_issue_said(litryn_problem_words *w, const litryn_semantic_issue *issue)
{
    const unsigned code = litryn_semantic_issue_code(issue);
    const char *text = litryn_problem_text(code);
    if (issue->label[0])
    {
        litryn_spelling named;
        litryn_spelling_init(&named, w->allocator);
        const bool spelled = puts_text(&named, text) && puts_text(&named, " (") &&
                             puts_text(&named, issue->label) && puts_text(&named, ")");
        const char *whole = held(w, &named, spelled);
        text = whole ? whole : text;
    }
    return problem_said(w, code, text, issue->origin);
}

const char *litryn_problem_syntax_said(litryn_syntax_diagnostic_code code)
{
    const char *text = litryn_problem_text((unsigned)code);
    return text ? text : litryn_syntax_diagnostic_name(code);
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
                                        .text =
                                            hint == LITRYN_PUBLISHING_HINT_NONE
                                                ? litryn_problem_text(unnamed)
                                                : litryn_problem_hint_said(w, hint, origin, NULL),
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
    static const char *const names[] = {"unspecified",   "storage",     "payload",  "instruction",
                                        "native",        "table",       "registry", "binding",
                                        "content graph", "content flow"};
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
