#include "language_project.h"
#include "document_problems.h"
#include "font_catalogue.h"
#include "language_evaluations.h"
#include "language_notes.h"
#include "language_syntax.h"
#include "preview_policy.h"
#include "problem_words.h"
#include "project_files.h"
#include "publication_compile.h"
#include <stdlib.h>
#include <string.h>

/* A file the document names, as it was found when it was asked for. */
typedef struct named_file
{
    const char *path;           /* As the document names it, held. */
    const char *whole;          /* From the top of the file system, held. */
    litryn_language_file *file; /* NULL for an image, a font or a profile. */
    litryn_platform_status status;
    bool present;        /* On the disk. */
    bool open;           /* The bank has the text the client had open, */
    litryn_u64 revision; /* at this revision. */
} named_file;

/* A Litryn file the document is made of now. */
typedef struct member
{
    litryn_language_file *file;
    const char *path; /* As the document names it, held; the main file's is `main_path`. */
    bool include;     /* The main file too; else a library. */
} member;

typedef struct problem
{
    litryn_language_file *file;
    size_t start, length;
    unsigned code;
    size_t order;     /* As it was found. */
    const char *text; /* Held. */
} problem;

/* What the text of a file can name: the document's names in what it is made of, and in a library
 * its own. */
typedef struct scope
{
    const litryn_language_file *library; /* NULL for the document's. */
    litryn_language_scope names;
    litryn_language_scope said;     /* Those read the last time, by which its problems are said, */
    const litryn_publishing *graph; /* and what they are declared in; NULL without one. */
    litryn_language_notes notes;    /* What a look at the places of problems gave with `said`. */
} scope;

/* Problems, and what they say. */
typedef struct problems
{
    litryn_vector all; /* problem */
    litryn_held_text texts;
} problems;

struct litryn_language_project
{
    litryn_allocator allocator;
    litryn_language_files *files;
    litryn_language_file *main;
    const char *main_path; /* A path for it that the bank takes. */
    litryn_held_names names;
    /* What is read of a main file that is not open. */
    litryn_language_document closed;
    bool closed_read;
    litryn_platform_status closed_status;
    bool closed_present;

    litryn_library_bank *bank;
    litryn_project_files reader;
    litryn_vector named;   /* named_file: all that was asked for since `bank` was made. */
    litryn_vector members; /* member: the main file first. */
    size_t looked;         /* The bank's images that were decoded, in its order. */
    bool anew;             /* A file on the disk changed: `bank` is not what is there. */
    bool stale;

    litryn_language_file *edited; /* The file last edited. */
    const member *own;            /* The one the book is composed from; valid while not stale, */
    size_t carried;               /* and how often its text's result was replaced by then. */
    litryn_library_book book;
    bool composed; /* `book` holds the document. */
    /* The next reading's is made from it, unless a text it was made of went. */
    litryn_publishing_report graph;
    size_t graphs; /* How often the document was read whole for one, a measurement. */

    litryn_vector scopes; /* scope: the document's first. */

    litryn_problem_words words;
    litryn_language_scope said; /* What the text they are about can name, borrowed of `scopes`. */
    problems found;             /* Without evaluating. */
    problems evaluated; /* By the last evaluation of every text, moved with the edits since. */
    problems finding;   /* By the one that goes on. */
    litryn_language_evaluations texts;
    size_t next; /* The one it goes on with. */
};

static litryn_result problems_init(problems *p, litryn_allocator allocator)
{
    litryn_held_text_init(&p->texts, allocator);
    return litryn_vector_init(&p->all, allocator, sizeof(problem), _Alignof(problem));
}

static void problems_clear(problems *p)
{
    litryn_vector_clear(&p->all);
    litryn_held_text_destroy(&p->texts);
}

static void problems_destroy(problems *p)
{
    problems_clear(p);
    litryn_vector_destroy(&p->all);
}

/* The text of a member: its trees where it is open or the main file, else the bank's. */
typedef struct member_text
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;       /* NULL when there is none. */
    const litryn_authored_result *authored; /* Its source alone, */
    litryn_source_id id;                    /* and what that was lowered under. */
} member_text;

static member_text text_of(const litryn_language_project *p, const member *m)
{
    const litryn_language_document *d = m->file->open        ? &m->file->text
                                        : m->file == p->main ? &p->closed
                                                             : NULL;
    if (d)
    {
        return (member_text){d->source, d->syntax, d->authored, LITRYN_LANGUAGE_SOURCE};
    }
    const litryn_library_module *module = litryn_library_bank_find(p->bank, m->path);
    if (!module)
    {
        return (member_text){0};
    }
    const litryn_library_view view = litryn_library_module_view(module);
    return (member_text){view.source, view.syntax, view.authored, view.source_id};
}

/* The folder a document's paths start at: the one its main file stands in, else none. */
static litryn_project_root root_of(const litryn_language_project *p)
{
    return p->main->path[0] ? litryn_project_root_of(p->main->path) : (litryn_project_root){0};
}

static litryn_result copy_text(const litryn_source *source, litryn_allocator allocator,
                               litryn_vector *out)
{
    const size_t length = litryn_source_length(source);
    litryn_vector bytes = {0};
    litryn_result r = litryn_vector_init(&bytes, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&bytes, length) : r;
    r = r == LITRYN_OK && length
            ? litryn_source_copy(source, litryn_source_revision(source), 0, length, bytes.data)
            : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return r;
    }
    bytes.length = length;
    *out = bytes;
    return LITRYN_OK;
}

static named_file *find_named(const litryn_language_project *p, const char *path)
{
    named_file *named = p->named.data;
    for (size_t i = 0; i < p->named.length; ++i)
    {
        if (!strcmp(named[i].path, path))
        {
            return named + i;
        }
    }
    return NULL;
}

/* Reads a file the document names (litryn_project_reader): the text the client has open, unless a
 * link leads there, else the disk's. */
static litryn_result read_named(void *user, const litryn_publishing_dependency *wanted,
                                litryn_vector *out)
{
    litryn_language_project *p = user;
    const litryn_project_root root = root_of(p);
    if (!root.path)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    named_file named = {0};
    litryn_project_file disk;
    litryn_result found = litryn_project_file_read(p->allocator, root, wanted->path, &disk);
    named.status = disk.status;
    named.present = disk.present;
    litryn_result r = found == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : found;
    r = r == LITRYN_OK ? litryn_held_names_copy(&p->names, wanted->path, &named.path) : r;
    r = r == LITRYN_OK ? litryn_held_names_copy(&p->names, disk.path.bytes, &named.whole) : r;
    if (r == LITRYN_OK && !wanted->asset)
    {
        r = litryn_language_file_at(p->files, named.whole, &named.file);
        if (r == LITRYN_OK && named.file->open && (found == LITRYN_OK || !disk.present))
        {
            const litryn_source *source = named.file->text.source;
            named.open = true;
            named.revision = litryn_source_revision(source);
            litryn_vector_destroy(&disk.bytes);
            disk.bytes = (litryn_vector){0};
            found = r = copy_text(source, p->allocator, &disk.bytes);
        }
    }
    /* One it was asked for before, and had no memory to keep, stands there already. */
    named_file *known = r == LITRYN_OK ? find_named(p, named.path) : NULL;
    if (known)
    {
        *known = named;
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_vector_push(&p->named, &named, sizeof(named));
    }
    if (r == LITRYN_OK && found == LITRYN_OK)
    {
        *out = disk.bytes;
        disk.bytes = (litryn_vector){0};
    }
    litryn_project_file_release(&disk);
    return r == LITRYN_OK ? found : r;
}

/* The file at `path`, read when it was not asked for yet: *out NULL when there is none to read. */
static litryn_result ask_for(litryn_language_project *p, const char *path, bool include,
                             litryn_language_file **out)
{
    const litryn_publishing_dependency wanted = {
        .kind = LITRYN_PUBLISHING_DEPENDENCY_MISSING, .path = path, .include = include};
    bool more = false;
    const litryn_result r = litryn_project_files_supply(&p->reader, &wanted, 1, &more);
    const named_file *named = r == LITRYN_OK ? find_named(p, path) : NULL;
    /* One the client made since is there though the disk had none. */
    const bool there =
        named && named->file &&
        (litryn_library_bank_find(p->bank, path) || (named->file->open && !named->present));
    *out = there ? named->file : NULL;
    return r;
}

/* The bank with a member's text as the client has it. */
static litryn_result supply_open(litryn_language_project *p, const member *m)
{
    const litryn_source *source = m->file->text.source;
    named_file *named = find_named(p, m->path);
    if (named && named->open && named->revision == litryn_source_revision(source))
    {
        return LITRYN_OK;
    }
    litryn_vector bytes;
    litryn_result r = copy_text(source, p->allocator, &bytes);
    if (r == LITRYN_OK)
    {
        r = litryn_project_supply(p->bank, m->path, bytes.data, bytes.length, false);
        litryn_vector_destroy(&bytes);
    }
    if (r == LITRYN_OK && named)
    {
        named->open = true;
        named->revision = litryn_source_revision(source);
    }
    return r;
}

/* The path of the file a call names at the root of a text (litryn_language_path_named), held; NULL
 * when it names none. */
static litryn_result named_path(litryn_language_project *p, member_text text,
                                const litryn_language_call *call, bool *include, const char **out)
{
    litryn_spelling path;
    const litryn_language_bytes named =
        litryn_language_path_named(text.source, text.syntax, call, include);
    *out = NULL;
    if (!named.length)
    {
        return LITRYN_OK;
    }
    litryn_spelling_init(&path, p->allocator);
    litryn_result r = litryn_language_spell(text.source, named, &path);
    r = r == LITRYN_OK && litryn_library_path_valid((const unsigned char *)path.bytes, path.length)
            ? litryn_held_names_hold(&p->names, path.bytes, path.length, out)
            : r;
    litryn_spelling_destroy(&path);
    return r;
}

/* Every Litryn file the document names now, each read once. All are read before the book is
 * composed, which would find them missing one at a time. */
static litryn_result gather_members(litryn_language_project *p)
{
    litryn_vector_clear(&p->members);
    const member main = {.file = p->main, .path = p->main_path, .include = true};
    litryn_result r = litryn_vector_push(&p->members, &main, sizeof(main));
    for (size_t i = 0; r == LITRYN_OK && i < p->members.length; ++i)
    {
        const member m = ((const member *)p->members.data)[i];
        const member_text text = text_of(p, &m);
        if (!m.include || !text.syntax)
        {
            continue;
        }
        litryn_language_calls calls =
            litryn_language_calls_in(text.syntax, litryn_syntax_tree_root(text.syntax));
        for (litryn_language_call call; r == LITRYN_OK && litryn_language_next_call(&calls, &call);)
        {
            member next = {0};
            r = named_path(p, text, &call, &next.include, &next.path);
            r = r == LITRYN_OK && next.path ? ask_for(p, next.path, next.include, &next.file) : r;
            for (size_t k = 0; next.file && k < p->members.length; ++k)
            {
                const member *known = (const member *)p->members.data + k;
                next.file = known->file == next.file ? NULL : next.file;
            }
            r = r == LITRYN_OK && next.file ? litryn_vector_push(&p->members, &next, sizeof(next))
                                            : r;
        }
    }
    return r;
}

/* The member the book is composed from: the one whose own trees are read, so an open one with a
 * problem of its syntax, for any other file that has one refuses the whole document; else the one
 * edited last, whose trees are there already. */
static const member *choose_own(const litryn_language_project *p)
{
    const member *members = p->members.data;
    const member *chosen = members;
    for (size_t i = 0; i < p->members.length; ++i)
    {
        const member_text text = text_of(p, members + i);
        if (!members[i].include || !(members[i].file->open || !i) || !text.syntax)
        {
            continue;
        }
        if (litryn_syntax_tree_diagnostic_count(text.syntax))
        {
            return members + i;
        }
        chosen = members[i].file == p->edited ? members + i : chosen;
    }
    return chosen;
}

/* The book from `own`, whose text keeps what the book left of it for the next edit, and its graph,
 * made from the `last` one where that can be, the bank holding every other open file as it is now.
 */
static litryn_result compose(litryn_language_project *p, const member *own,
                             litryn_publishing **last)
{
    const member_text text = text_of(p, own);
    const bool main = own->file == p->main;
    litryn_result r = text.syntax ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY;
    for (size_t i = 0; r == LITRYN_OK && i < p->members.length; ++i)
    {
        const member *m = (const member *)p->members.data + i;
        r = m != own && m->file->open ? supply_open(p, m) : r;
    }
    if (r == LITRYN_OK && !main && !p->main->open)
    {
        litryn_vector bytes;
        r = copy_text(p->closed.source, p->allocator, &bytes);
        if (r == LITRYN_OK)
        {
            r = litryn_project_supply(p->bank, p->main_path, bytes.data, bytes.length, false);
            litryn_vector_destroy(&bytes);
        }
    }
    const litryn_publishing_derivation from = {.give = last};
    const litryn_project_document document = {.source = text.source,
                                              .syntax = text.syntax,
                                              .id = LITRYN_LANGUAGE_SOURCE,
                                              .lowered = text.authored,
                                              .stand_ins = true,
                                              .from = &from,
                                              .main = main ? NULL : p->main_path,
                                              .own = main ? NULL : own->path};
    r = r == LITRYN_OK
            ? litryn_project_files_compose(&p->reader, &document, &p->book, &p->composed, &p->graph)
            : r;
    litryn_language_document *d = own->file->open ? &own->file->text : &p->closed;
    if (r == LITRYN_OK && p->book.own)
    {
        litryn_language_document_carry(d, p->book.own);
        p->book.own = NULL;
    }
    p->own = own;
    p->carried = d->carried;
    return r;
}

/* The composed document, or what `own` lowers to alone. */
static const litryn_authored_result *authored_of(const litryn_language_project *p)
{
    return p->book.authored ? p->book.authored : text_of(p, p->own).authored;
}

static litryn_result scope_of(litryn_language_project *p, const litryn_language_file *library,
                              scope **out)
{
    scope *scopes = p->scopes.data;
    size_t i = 0;
    while (i < p->scopes.length && scopes[i].library != library)
    {
        ++i;
    }
    litryn_result r = LITRYN_OK;
    if (i == p->scopes.length)
    {
        scope one = {.library = library};
        r = litryn_language_notes_init(&one.notes, p->allocator);
        r = r == LITRYN_OK ? litryn_vector_push(&p->scopes, &one, sizeof(one)) : r;
    }
    *out = r == LITRYN_OK ? (scope *)p->scopes.data + i : NULL;
    return r;
}

/* A text is another one now, or the files on the disk are read anew: every place is looked at again
 * and the graph is made whole. */
static void forget(litryn_language_project *p)
{
    litryn_publishing_report_destroy(&p->graph);
    scope *scopes = p->scopes.data;
    for (size_t i = 0; i < p->scopes.length; ++i)
    {
        litryn_language_notes_clear(&scopes[i].notes);
    }
}

static litryn_result names_said(void *user, const litryn_language_scope **out)
{
    const litryn_language_project *p = user;
    *out = &p->said;
    return LITRYN_OK;
}

/* What the words are said from: `m`'s own text and what it can name as it was read now, as
 * `litryn compile` reads it, and when it is `own` the document. */
static litryn_result set_words(litryn_language_project *p, const member *m, problems *into)
{
    const member_text text = text_of(p, m);
    scope *of = NULL;
    const litryn_result r = scope_of(p, m->include ? NULL : m->file, &of);
    if (r != LITRYN_OK)
    {
        return r;
    }
    p->said = of->said;
    p->words = (litryn_problem_words){.allocator = p->allocator,
                                      .texts = &into->texts,
                                      .source = text.source,
                                      .syntax = text.syntax,
                                      .host = {.user = p, .names = names_said},
                                      .graph = of->graph,
                                      .book = m == p->own ? &p->book : NULL,
                                      .libraries = p->bank};
    return LITRYN_OK;
}

static const member *member_at(const litryn_language_project *p, const char *path)
{
    const member *members = p->members.data;
    for (size_t i = 0; i < p->members.length; ++i)
    {
        if (!strcmp(members[i].path, path))
        {
            return members + i;
        }
    }
    return NULL;
}

/* The member whose bytes an origin of the document names; NULL for none, whose problems are told in
 * the main file. */
static const member *member_of(const litryn_language_project *p, litryn_authored_origin origin)
{
    const litryn_library_include *file = litryn_library_book_file(&p->book, origin);
    return file ? member_at(p, file->path) : p->own;
}

/* Adds one, said as `text`, at bytes of `file`. */
static litryn_result add(litryn_language_project *p, problems *into, litryn_language_file *file,
                         size_t start, size_t length, unsigned code, const char *text)
{
    const problem one = {.file = file,
                         .start = start == SIZE_MAX ? 0 : start,
                         .length = start == SIZE_MAX ? 0 : length,
                         .code = code,
                         .order = into->all.length,
                         .text = text ? text : ""};
    return p->words.lost ? LITRYN_ERROR_OUT_OF_MEMORY
                         : litryn_vector_push(&into->all, &one, sizeof(one));
}

static litryn_result add_at(litryn_language_project *p, problems *into,
                            litryn_authored_origin origin, unsigned code, const char *text)
{
    const member *m = member_of(p, origin);
    return add(p, into, m ? m->file : p->main, origin.start, origin.length, code, text);
}

static litryn_result add_refusal(litryn_language_project *p, problems *into,
                                 const litryn_problem_refusal *said)
{
    const member *m = said->file ? member_at(p, said->file) : NULL;
    return m ? add(p, into, m->file, said->start, said->length, said->code, said->text)
             : add_at(p, into,
                      said->file ? (litryn_authored_origin){.start = SIZE_MAX} : said->origin,
                      said->code, said->text);
}

/* What the place of a problem in member `m` adds to its text, looked at where that is not known;
 * NULL for one that is in none, or says it without. */
static litryn_result look(litryn_language_project *p, const member *m,
                          const litryn_document_problem *told, const char **out)
{
    const size_t start = told->origin.start;
    scope *of = NULL;
    *out = NULL;
    if (!m || !litryn_problem_placed(told))
    {
        return LITRYN_OK;
    }
    const litryn_result r = scope_of(p, m->include ? NULL : m->file, &of);
    *out =
        r == LITRYN_OK ? litryn_language_notes_find(&of->notes, m->file, start, told->code) : NULL;
    if (r != LITRYN_OK || *out)
    {
        return r;
    }
    *out = litryn_problem_beside(&p->words, told);
    return p->words.lost ? LITRYN_ERROR_OUT_OF_MEMORY
                         : litryn_language_notes_keep(&of->notes, m->file, start, told->code, *out);
}

/* Adds what the list `found` holds, of the document or, where the words are said of a member that
 * it is not made of yet, of `m` alone. */
static litryn_result add_list(litryn_language_project *p, problems *into, const member *m,
                              const litryn_vector *found)
{
    const litryn_document_problem *all = found->data;
    litryn_result r = LITRYN_OK;
    scope *scopes = p->scopes.data;
    for (size_t i = 0; i < p->scopes.length; ++i)
    {
        litryn_language_notes_settle(&scopes[i].notes);
    }
    for (size_t i = 0; r == LITRYN_OK && i < found->length; ++i)
    {
        const litryn_authored_origin at = all[i].origin;
        const member *of = m ? m : member_of(p, at);
        const char *beside = NULL;
        r = look(p, of, &all[i], &beside);
        r = r == LITRYN_OK ? add(p, into, of ? of->file : p->main, at.start, at.length, all[i].code,
                                 litryn_problem_said(&p->words, &all[i], beside))
                           : r;
    }
    return r;
}

/* What is wrong with a member by itself: its syntax, and as long as the document is not composed,
 * what it lowers to; and what keeps a library from being used. */
static litryn_result find_in(litryn_language_project *p, const member *m, litryn_vector *found)
{
    const member_text text = text_of(p, m);
    const size_t count = text.syntax ? litryn_syntax_tree_diagnostic_count(text.syntax) : 0;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_syntax_diagnostic d;
        r = litryn_syntax_tree_diagnostic(text.syntax, i, &d);
        r = r == LITRYN_OK ? add(p, &p->found, m->file, d.start, d.length, (unsigned)d.code,
                                 litryn_problem_syntax_said(d.code))
                           : r;
    }
    if (r == LITRYN_OK && !p->composed && m != p->own && m->file->open && text.authored)
    {
        litryn_vector_clear(found);
        r = set_words(p, m, &p->found);
        r = r == LITRYN_OK ? litryn_problems_written(text.authored, found) : r;
        r = r == LITRYN_OK ? add_list(p, &p->found, m, found) : r;
    }
    if (r == LITRYN_OK && !m->include && !count)
    {
        const litryn_library_module *module = litryn_library_bank_find(p->bank, m->path);
        const litryn_library_problem refused = litryn_library_module_view(module).problem;
        r = refused.outcome == LITRYN_LIBRARY_VALID
                ? r
                : add(p, &p->found, m->file, refused.start, refused.length,
                      LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                          (unsigned)LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED,
                      refused.message);
    }
    return r;
}

/* Why there is no graph; not for what only Lua would tell. */
static litryn_result add_graph_refusal(litryn_language_project *p)
{
    const litryn_publishing_report *g = &p->graph;
    const litryn_publishing_dependency *file =
        g->outcome == LITRYN_PUBLISHING_DEPENDENCY ? &g->dependency : NULL;
    const litryn_problem_refusal said =
        litryn_problem_graph_said(&p->words, file, g->hint, g->origin, true);
    return g->hint == LITRYN_PUBLISHING_HINT_LUA_TRUST ? LITRYN_OK
                                                       : add_refusal(p, &p->found, &said);
}

/* Each family that a `font-family` names and there is not. */
static litryn_result unknown_families(litryn_language_project *p, litryn_vector *found)
{
    litryn_publishing_view graph;
    const litryn_result r = litryn_publishing_get(p->graph.result, &graph);
    return r == LITRYN_OK ? litryn_font_catalogue_unknown(&graph, authored_of(p), NULL,
                                                          LITRYN_PUBLICATION_BASELINE_FAMILY, found)
                          : r;
}

/* What the document as a whole tells, its graph or, where it has none, its files, and why. */
static litryn_result find_whole(litryn_language_project *p, litryn_vector *found)
{
    const bool graph = p->graph.outcome == LITRYN_PUBLISHING_READY;
    litryn_vector_clear(found);
    litryn_result r = graph ? litryn_document_problems(p->graph.result, authored_of(p), found)
                            : litryn_problems_written(authored_of(p), found);
    if (r == LITRYN_OK && graph)
    {
        litryn_problems_untrusted(found, p->graph.result);
        r = unknown_families(p, found);
    }
    r = r == LITRYN_OK ? add_list(p, &p->found, NULL, found) : r;
    return r != LITRYN_OK || graph ? r : add_graph_refusal(p);
}

/* The evaluation of a text of the document without its Lua, whichever it is asked for. */
static litryn_document_request evaluation_of(const litryn_language_project *p)
{
    litryn_document_request q = litryn_preview_policy(text_of(p, p->own).source, authored_of(p));
    q.untrusted = true;
    q.document.publishing = p->graph.result;
    q.baseline.font_family = LITRYN_PUBLICATION_BASELINE_FAMILY;
    q.baseline.font_family_length = strlen(LITRYN_PUBLICATION_BASELINE_FAMILY);
    q.baseline.code_family = LITRYN_PUBLICATION_CODE_FAMILY;
    q.baseline.date = litryn_platform_today();
    return q;
}

/* Everything that is wrong without evaluating a text, into `found`. */
static litryn_result find_problems(litryn_language_project *p)
{
    litryn_vector found;
    problems_clear(&p->found);
    litryn_result r = litryn_problems_init(&found, p->allocator);
    for (size_t i = 0; r == LITRYN_OK && i < p->members.length; ++i)
    {
        r = find_in(p, (const member *)p->members.data + i, &found);
    }
    r = r == LITRYN_OK ? set_words(p, p->own, &p->found) : r;
    r = r == LITRYN_OK ? find_whole(p, &found) : r;
    litryn_vector_destroy(&found);
    if (r != LITRYN_OK || p->graph.outcome != LITRYN_PUBLISHING_READY)
    {
        return r;
    }
    const litryn_document_request request = evaluation_of(p);
    return litryn_language_evaluations_read(&p->texts, &request);
}

/* What is known of places stands while there are the names they were looked at with. */
static void compare_names(scope *of, const litryn_language_names *before,
                          const litryn_language_names *now)
{
    if (!litryn_language_names_same(before, now))
    {
        litryn_language_notes_clear(&of->notes);
    }
}

/* Takes the names of what was read, `whole` when all of its text could be. Without a graph nothing
 * is said of any, and those of before are kept for who writes on. */
static litryn_result take_names(litryn_language_project *p, const litryn_language_file *library,
                                member_text text, const litryn_publishing *graph, bool whole)
{
    scope *of = NULL;
    litryn_language_names names = {0};
    litryn_result r = scope_of(p, library, &of);
    r = r == LITRYN_OK && graph ? litryn_language_names_make(p->allocator, text.source, text.id,
                                                             text.authored, graph, &names)
                                : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    compare_names(of, of->said.lists + LITRYN_LANGUAGE_NOW, &names);
    if (graph)
    {
        litryn_language_scope_read(&of->names, &names, whole);
    }
    of->graph = graph;
    of->said = litryn_language_scope_now(&of->names, graph != NULL);
    return LITRYN_OK;
}

/* Which file of the document's graph a member is, as an origin names it; UINT32_MAX for none. */
static litryn_u32 entry_of(const litryn_language_project *p, const member *m)
{
    size_t i = 0;
    while (m != p->own && i < p->book.count && strcmp(p->book.files[i].path, m->path))
    {
        ++i;
    }
    return m == p->own ? 0 : i < p->book.count ? (litryn_u32)i + 1 : UINT32_MAX;
}

/* Reads what the document's files name in their declarations; of `library`, what its own does.
 * `graph` is that of either, NULL for none, made of `authored`. */
static litryn_result take_written(litryn_language_project *p, const litryn_language_file *library,
                                  const litryn_authored_result *authored,
                                  const litryn_publishing *graph)
{
    scope *of = NULL;
    litryn_language_names names = {0};
    litryn_vector texts;
    litryn_result r =
        litryn_vector_init(&texts, p->allocator, sizeof(litryn_publishing_text_origin),
                           _Alignof(litryn_publishing_text_origin));
    r = r == LITRYN_OK && graph ? litryn_publishing_text_origins(graph, authored, &texts) : r;
    r = r == LITRYN_OK ? scope_of(p, library, &of) : r;
    for (size_t i = 0; r == LITRYN_OK && i < p->members.length; ++i)
    {
        const member *m = (const member *)p->members.data + i;
        const member_text text = text_of(p, m);
        const bool has = library ? m->file == library && !m->include : m->include;
        const litryn_u32 entry = library ? 0 : entry_of(p, m);
        r = has && text.syntax
                ? litryn_language_names_write(p->allocator, text.source, text.syntax,
                                              graph && entry != UINT32_MAX ? &texts : NULL, entry,
                                              &names)
                : r;
    }
    litryn_vector_destroy(&texts);
    if (r != LITRYN_OK)
    {
        litryn_language_names_destroy(&names);
        return r;
    }
    compare_names(of, of->said.lists + LITRYN_LANGUAGE_WRITTEN, &names);
    litryn_language_scope_written(&of->names, &names);
    of->said.lists[LITRYN_LANGUAGE_WRITTEN] = of->names.lists[LITRYN_LANGUAGE_WRITTEN];
    return LITRYN_OK;
}

/* Reads the names the document declares, and those of each library that is open. One that has no
 * graph keeps those it had of one. */
static litryn_result find_names(litryn_language_project *p)
{
    const bool ready = p->graph.outcome == LITRYN_PUBLISHING_READY;
    const litryn_publishing *graph = ready ? p->graph.result : NULL;
    litryn_result r = take_written(p, NULL, authored_of(p), graph);
    bool whole = true;
    for (size_t i = 0; r == LITRYN_OK && i < p->members.length; ++i)
    {
        const member *m = (const member *)p->members.data + i;
        const member_text text = text_of(p, m);
        const bool clean = text.syntax && !litryn_syntax_tree_diagnostic_count(text.syntax);
        const bool library = m->file->open && !m->include;
        whole = whole && clean;
        const litryn_library_module *module =
            library ? litryn_library_bank_find(p->bank, m->path) : NULL;
        const litryn_library_view view =
            module ? litryn_library_module_view(module) : (litryn_library_view){0};
        r = library ? take_written(p, m->file, view.authored, view.graph) : r;
        if (r == LITRYN_OK && library)
        {
            r = take_names(p, m->file,
                           (member_text){view.source, view.syntax, view.authored, view.source_id},
                           view.graph, clean);
        }
    }
    member_text own = text_of(p, p->own);
    own.authored = authored_of(p);
    return r == LITRYN_OK ? take_names(p, NULL, own, graph, whole) : r;
}

/* The files on the disk are read anew, into a bank of their own. */
static litryn_result begin_anew(litryn_language_project *p)
{
    litryn_library_bank *bank = NULL;
    litryn_result r = litryn_library_bank_create(p->allocator, &bank);
    if (r != LITRYN_OK)
    {
        return r;
    }
    forget(p);
    litryn_library_book_destroy(&p->book);
    litryn_project_files_destroy(&p->reader);
    litryn_library_bank_destroy(p->bank);
    litryn_vector_clear(&p->named);
    p->bank = bank;
    litryn_project_files_init(&p->reader, p->allocator, bank, read_named, p);
    p->looked = 0;
    p->anew = false;
    return LITRYN_OK;
}

/* The text of the main file while it is not open, read once until the disk's changes. One that
 * cannot be read is empty. */
static litryn_result read_closed(litryn_language_project *p)
{
    if (p->main->open || p->closed_read)
    {
        return LITRYN_OK;
    }
    litryn_vector bytes = {0};
    litryn_result r =
        litryn_platform_read_file(p->allocator, p->main->path, SIZE_MAX, &bytes, &p->closed_status);
    p->closed_present = r == LITRYN_OK;
    r = r == LITRYN_ERROR_OUT_OF_MEMORY
            ? r
            : litryn_language_document_open(p->allocator, bytes.data, bytes.length, &p->closed);
    litryn_vector_destroy(&bytes);
    p->closed_read = r == LITRYN_OK;
    return r;
}

static void forget_closed(litryn_language_project *p)
{
    if (p->closed_read)
    {
        litryn_language_document_close(&p->closed);
    }
    p->closed_read = false;
    forget(p);
}

litryn_result litryn_language_project_create(litryn_allocator allocator,
                                             litryn_language_files *files,
                                             litryn_language_file *main,
                                             litryn_language_project **out)
{
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_language_project),
                                      _Alignof(litryn_language_project), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_language_project *p = memory;
    *p = (litryn_language_project){
        .allocator = allocator, .files = files, .main = main, .anew = true, .stale = true};
    litryn_held_names_init(&p->names, allocator);
    r = litryn_vector_init(&p->named, allocator, sizeof(named_file), _Alignof(named_file));
    r = r == LITRYN_OK
            ? litryn_vector_init(&p->members, allocator, sizeof(member), _Alignof(member))
            : r;
    r = r == LITRYN_OK ? litryn_language_evaluations_init(&p->texts, allocator,
                                                          litryn_publication_projection_limits())
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&p->scopes, allocator, sizeof(scope), _Alignof(scope))
                       : r;
    r = r == LITRYN_OK ? problems_init(&p->found, allocator) : r;
    r = r == LITRYN_OK ? problems_init(&p->evaluated, allocator) : r;
    r = r == LITRYN_OK ? problems_init(&p->finding, allocator) : r;
    /* A bank takes no path but plain ones: any other name is given one nobody would write. */
    const char *slash = litryn_platform_last_separator(main->path);
    const char *name = slash ? slash + 1 : main->path;
    const bool plain = litryn_library_path_valid((const unsigned char *)name, strlen(name));
    r = r == LITRYN_OK
            ? litryn_held_names_copy(&p->names, plain ? name : "-main-.litryn", &p->main_path)
            : r;
    if (r != LITRYN_OK)
    {
        litryn_language_project_destroy(p);
        return r;
    }
    *out = p;
    return LITRYN_OK;
}

void litryn_language_project_destroy(litryn_language_project *p)
{
    if (!p)
    {
        return;
    }
    litryn_library_book_destroy(&p->book);
    litryn_publishing_report_destroy(&p->graph);
    if (p->bank)
    {
        litryn_project_files_destroy(&p->reader);
    }
    litryn_library_bank_destroy(p->bank);
    forget_closed(p);
    problems_destroy(&p->found);
    problems_destroy(&p->evaluated);
    problems_destroy(&p->finding);
    litryn_language_evaluations_destroy(&p->texts);
    scope *scopes = p->scopes.data;
    for (size_t i = 0; i < p->scopes.length; ++i)
    {
        litryn_language_scope_destroy(&scopes[i].names);
        litryn_language_notes_destroy(&scopes[i].notes);
    }
    litryn_vector_destroy(&p->scopes);
    litryn_vector_destroy(&p->members);
    litryn_vector_destroy(&p->named);
    litryn_held_names_destroy(&p->names);
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_language_project));
}

const litryn_language_file *litryn_language_project_main(const litryn_language_project *p)
{
    return p->main;
}

/* The member that is `file`; NULL for none. */
static const member *member_for(const litryn_language_project *p, const litryn_language_file *file)
{
    const member *members = p->members.data;
    for (size_t i = 0; i < p->members.length; ++i)
    {
        if (members[i].file == file)
        {
            return members + i;
        }
    }
    return NULL;
}

bool litryn_language_project_holds(const litryn_language_project *p,
                                   const litryn_language_file *file)
{
    return file == p->main || member_for(p, file) != NULL;
}

void litryn_language_project_touch(litryn_language_project *p, litryn_language_file *file,
                                   const litryn_text_transition *edited)
{
    bool part = file == p->main;
    const named_file *named = p->named.data;
    for (size_t i = 0; i < p->named.length; ++i)
    {
        /* A file that is open no more is again what the disk has. */
        p->anew |= named[i].file == file && named[i].open && !file->open;
        part |= named[i].file == file;
    }
    if (!part)
    {
        return;
    }
    if (file == p->main && !edited)
    {
        forget_closed(p);
    }
    p->stale = true;
    if (!edited)
    {
        forget(p);
        return;
    }
    scope *scopes = p->scopes.data;
    for (size_t i = 0; i < p->scopes.length; ++i)
    {
        litryn_language_notes_follow(&scopes[i].notes, file, file->text.reread.data,
                                     file->text.reread.length);
    }
    p->edited = file;
    problem *all = p->evaluated.all.data;
    size_t kept = 0;
    for (size_t i = 0; i < p->evaluated.all.length; ++i)
    {
        if (all[i].file != file ||
            litryn_text_transition_map_old(edited, all[i].start, all[i].length, &all[i].start) ==
                LITRYN_OK)
        {
            all[kept++] = all[i];
        }
    }
    p->evaluated.all.length = kept;
}

void litryn_language_project_look(litryn_language_project *p)
{
    litryn_platform_status now;
    const named_file *named = p->named.data;
    for (size_t i = 0; i < p->named.length; ++i)
    {
        if (named[i].file && named[i].file->open)
        {
            continue;
        }
        const bool present = litryn_platform_status_of(named[i].whole, &now);
        p->anew |= present != named[i].present ||
                   (present && !litryn_platform_same_status(&now, &named[i].status));
    }
    if (p->closed_read)
    {
        const bool present = litryn_platform_status_of(p->main->path, &now);
        if (present != p->closed_present ||
            (present && !litryn_platform_same_status(&now, &p->closed_status)))
        {
            forget_closed(p);
            p->stale = true;
        }
    }
    p->stale |= p->anew;
}

bool litryn_language_project_stale(const litryn_language_project *p)
{
    /* Where the text's own result is what was read, a book it is in too may have left another. */
    return p->stale ||
           (!p->book.authored && p->own->file->open && p->own->file->text.carried != p->carried);
}

bool litryn_language_project_evaluates(const litryn_language_project *p)
{
    return !p->stale && p->next < p->texts.count;
}

bool litryn_language_project_waiting(const litryn_language_project *p)
{
    return litryn_language_project_evaluates(p) ||
           (!p->stale && p->looked < litryn_library_bank_asset_count(p->bank));
}

litryn_result litryn_language_project_read(litryn_language_project *p)
{
    p->stale = true;
    p->texts.count = 0;
    p->next = 0;
    litryn_result r = p->anew ? begin_anew(p) : LITRYN_OK;
    r = r == LITRYN_OK ? read_closed(p) : r;
    /* The last graph goes into this one. The book it was made of stays till then, so that no other
     * stands in its place: a graph knows by it what it was made of. */
    litryn_library_book book = p->book;
    litryn_publishing *last = p->graph.result;
    p->book = (litryn_library_book){0};
    p->graph.result = NULL;
    litryn_publishing_report_destroy(&p->graph);
    p->words.lost = false; /* What a reading that was given up had no memory to say. */
    r = r == LITRYN_OK ? gather_members(p) : r;
    r = r == LITRYN_OK ? compose(p, choose_own(p), &last) : r;
    if (r == LITRYN_OK && p->graph.hint == LITRYN_PUBLISHING_HINT_BOOK_DETACHED && !p->composed)
    {
        litryn_publishing_report_destroy(&p->graph);
        r = compose(p, p->members.data, &last);
    }
    litryn_publishing_destroy(last);
    litryn_library_book_destroy(&book);
    p->graphs += p->graph.builds;
    r = r == LITRYN_OK ? find_names(p) : r;
    r = r == LITRYN_OK ? find_problems(p) : r;
    if (r == LITRYN_OK && !p->texts.count)
    {
        problems_clear(&p->evaluated);
    }
    p->stale = r != LITRYN_OK;
    return r;
}

static litryn_result evaluate_next(litryn_language_project *p)
{
    if (!p->next)
    {
        problems_clear(&p->finding);
    }
    p->words.texts = &p->finding.texts;
    const size_t before = p->finding.all.length;
    const litryn_document_request request = evaluation_of(p);
    litryn_publishing_view view;
    litryn_document_report report = {0};
    litryn_vector found;
    litryn_result r = litryn_problems_init(&found, p->allocator);
    r = r == LITRYN_OK ? litryn_publishing_get(p->graph.result, &view) : r;
    r = r == LITRYN_OK
            ? litryn_language_evaluations_find(&p->texts, &request, p->next, &report, &found)
            : r;
    if (r == LITRYN_OK && report.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        litryn_problems_untrusted(&found, p->graph.result);
        r = add_list(p, &p->finding, NULL, &found);
    }
    else if (r == LITRYN_OK)
    {
        const char *library = !report.library ? NULL
                              : report.library <= view.use_count
                                  ? view.uses[report.library - 1].library
                                  : "";
        const litryn_problem_refusal said =
            litryn_problem_evaluation_said(&p->words, &report, library);
        r = add_refusal(p, &p->finding, &said);
    }
    litryn_vector_destroy(&found);
    litryn_document_evaluation_release(&report);
    if (r != LITRYN_OK)
    {
        p->words.lost = false;
        p->finding.all.length = before;
        return r;
    }
    if (++p->next == p->texts.count)
    {
        const problems last = p->evaluated;
        p->evaluated = p->finding;
        p->finding = last;
        problems_clear(&p->finding);
    }
    return LITRYN_OK;
}

/* Whether the next image can be decoded, as `litryn compile` does to paint it: one that cannot is a
 * problem where it is named. */
static litryn_result look_at_image(litryn_language_project *p)
{
#if LITRYN_NATIVE_RASTER
    const litryn_library_asset asset = litryn_library_bank_asset_at(p->bank, p->looked);
    if (asset.refusal == LITRYN_PUBLISHING_HINT_NONE &&
        litryn_resource_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
    {
        litryn_publishing_hint refused;
        litryn_raster_image *image = NULL;
        litryn_result r =
            litryn_project_image(p->allocator, asset.bytes, asset.length, &image, &refused);
        litryn_raster_image_destroy(image);
        if (r != LITRYN_OK && refused != LITRYN_PUBLISHING_HINT_NONE &&
            refused != LITRYN_PUBLISHING_HINT_IMAGE_MEMORY)
        {
            r = litryn_library_bank_hold_asset(p->bank, asset.path, asset.bytes, asset.length,
                                               refused);
            p->stale |= r == LITRYN_OK;
        }
        if (r == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            return r;
        }
    }
#endif
    ++p->looked;
    return LITRYN_OK;
}

litryn_result litryn_language_project_go_on(litryn_language_project *p, bool *news)
{
    const bool evaluates = litryn_language_project_evaluates(p);
    const litryn_result r = evaluates ? evaluate_next(p) : look_at_image(p);
    *news = r == LITRYN_OK && (evaluates ? p->next == p->texts.count : p->stale);
    return r;
}

static int by_place(const void *left, const void *right)
{
    const problem *a = left;
    const problem *b = right;
    return a->start != b->start ? (a->start > b->start) - (a->start < b->start)
           : a->code != b->code ? (a->code > b->code) - (a->code < b->code)
                                : (a->order > b->order) - (a->order < b->order);
}

/* The problems of one file, in the order they are told. */
static litryn_result gather_of(const litryn_language_project *p, const litryn_language_file *file,
                               litryn_vector *out)
{
    const problems *const both[] = {&p->found, &p->evaluated};
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; k < 2; ++k)
    {
        const problem *all = both[k]->all.data;
        for (size_t i = 0; r == LITRYN_OK && i < both[k]->all.length; ++i)
        {
            problem one = all[i];
            one.order += k ? p->found.all.length : 0;
            r = one.file == file ? litryn_vector_push(out, &one, sizeof(one)) : r;
        }
    }
    if (r == LITRYN_OK && out->length > 1)
    {
        qsort(out->data, out->length, sizeof(problem), by_place);
    }
    return r;
}

/* The lines of a member that is not open are found for the call. */
litryn_result litryn_language_project_tell(const litryn_language_project *p,
                                           const litryn_language_file *file, litryn_line_unit unit,
                                           litryn_json_writer *w)
{
    litryn_vector of = {0};
    litryn_result r = litryn_vector_init(&of, p->allocator, sizeof(problem), _Alignof(problem));
    r = r == LITRYN_OK ? gather_of(p, file, &of) : r;
    const member *m = member_for(p, file);
    const member_text text = m ? text_of(p, m) : (member_text){0};
    litryn_line_index lines = {0};
    const bool open = file->open;
    r = r == LITRYN_OK && of.length && !open && text.source
            ? litryn_line_index_create(p->allocator, text.source, &lines)
            : r;
    const litryn_language_view view = {
        .source = text.source, .lines = open ? &file->text.lines : &lines, .unit = unit};
    const problem *all = of.data;
    (void)litryn_json_put(w, "[");
    for (size_t i = 0; r == LITRYN_OK && text.source && i < of.length; ++i)
    {
        if (i && all[i].start == all[i - 1].start && all[i].code == all[i - 1].code)
        {
            continue; /* Two stages met it. */
        }
        (void)litryn_json_put(w, "%s{\"range\":", i ? "," : "");
        r = litryn_language_put_range(&view, w, all[i].start, all[i].start + all[i].length);
        (void)litryn_json_put(w, ",\"severity\":%d,\"code\":%u,\"source\":\"litryn\",\"message\":",
                              all[i].code < LITRYN_PUBLISHING_WARNING_BASE ? 1 : 2, all[i].code);
        (void)litryn_json_quoted(w, all[i].text);
        (void)litryn_json_put(w, "}");
    }
    (void)litryn_json_put(w, "]");
    litryn_line_index_destroy(&lines);
    litryn_vector_destroy(&of);
    return r == LITRYN_OK ? w->status : r;
}

/* Whether a problem says that nothing declares a name: a command's (2005, 3036), a target's (2001),
 * a style's (3170) or a shared value's (3029). */
static bool says_undeclared(unsigned code)
{
    const unsigned hint = code - LITRYN_PUBLISHING_HINT_PROBLEM_BASE;
    return code == 2000u + LITRYN_SEMANTIC_UNKNOWN_COMMAND ||
           code == 2000u + LITRYN_SEMANTIC_MISSING_TARGET ||
           hint == LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN ||
           hint == LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN ||
           hint == LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN;
}

bool litryn_language_project_undeclared(const litryn_language_project *p)
{
    const problems *const both[] = {&p->found, &p->evaluated};
    bool is = false;
    for (size_t k = 0; k < 2; ++k)
    {
        const problem *all = both[k]->all.data;
        for (size_t i = 0; !is && i < both[k]->all.length; ++i)
        {
            is = says_undeclared(all[i].code);
        }
    }
    return is;
}

size_t litryn_language_project_looked(const litryn_language_project *p)
{
    const scope *scopes = p->scopes.data;
    size_t looked = 0;
    for (size_t i = 0; i < p->scopes.length; ++i)
    {
        looked += scopes[i].notes.looked;
    }
    return looked;
}

size_t litryn_language_project_graphs(const litryn_language_project *p)
{
    return p->graphs;
}

size_t litryn_language_project_evaluated(const litryn_language_project *p, size_t *whole)
{
    *whole = p->texts.whole;
    return p->texts.made;
}

const litryn_language_scope *litryn_language_project_names(const litryn_language_project *p,
                                                           const litryn_language_file *file)
{
    const member *m = member_for(p, file);
    const litryn_language_file *library = m && !m->include ? file : NULL;
    const scope *scopes = p->scopes.data;
    for (size_t i = 0; i < p->scopes.length; ++i)
    {
        if (scopes[i].library == library)
        {
            return &scopes[i].names;
        }
    }
    return NULL;
}

/* The text of a member as an answer is told of it. */
static litryn_language_text text_named(const litryn_language_project *p, const member *m)
{
    const member_text text = text_of(p, m);
    return text.syntax
               ? (litryn_language_text){.uri = m->file->uri,
                                        .source = text.source,
                                        .syntax = text.syntax,
                                        .authored = text.authored,
                                        .source_id = text.id,
                                        .lines = m->file->open ? &m->file->text.lines : NULL}
               : (litryn_language_text){0};
}

litryn_language_text litryn_language_project_text(const litryn_language_project *p,
                                                  const litryn_language_file *file,
                                                  const char *path)
{
    const member *of = member_for(p, file);
    const bool library = of && !of->include;
    const member *m = path[0] ? member_at(p, path) : library ? of : p->members.data;
    return m ? text_named(p, m) : (litryn_language_text){0};
}

const litryn_publishing *litryn_language_project_graph(const litryn_language_project *p,
                                                       litryn_language_text *of)
{
    const bool read =
        !p->stale && p->own && p->graph.outcome == LITRYN_PUBLISHING_READY && p->graph.result;
    *of = read ? text_named(p, p->own) : (litryn_language_text){0};
    return read ? p->graph.result : NULL;
}

litryn_result litryn_language_project_list(const litryn_language_project *p, const char *folder,
                                           litryn_vector *out)
{
    const litryn_project_root root = root_of(p);
    return root.path ? litryn_project_folder_list(p->allocator, root, folder, out) : LITRYN_OK;
}
