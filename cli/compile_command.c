#include "compile_command.h"
#include "authored_lower.h"
#include "command_manifest.h"
#include "compatibility.h"
#include "editor_protocol.h"
#include "host_publication.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "native_policy.h"
#include "preview_policy.h"
#include "project_reader.h"
#include "publication_compile.h"
#include "resource_digest.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum
{
    EXIT_DONE = 0,
    EXIT_OPERATIONAL = 1,
    EXIT_USAGE = 2,
    EXIT_LANGUAGE = 3,
    EXIT_GEOMETRY = 4,
    EXIT_DEPENDENCY = 5,
    EXIT_WORK = 6,
    EXIT_BLOCKED = 7,
    EXIT_NO_PAGES = 8
};

#define DIAGNOSTICS 32
#define NO_OFFSET SIZE_MAX
/* No fixed allowance, like the interactive worker (ROADMAP D11): the host counts its live bytes and
 * refuses only when an allocation really fails. */
#define HOST_BYTES SIZE_MAX

static const char help[] =
    "Usage: litryn compile INPUT -o OUTPUT [options]\n"
    "\n"
    "Compose one source document and write its final output. INPUT is never changed.\n"
    "\n"
    "  -o OUTPUT         Output file; optional with --check\n"
    "  --format FORMAT   pdf, svg or facts; otherwise from .pdf, .svg or .ltf on OUTPUT\n"
    "  --pdf-standard x4 Write PDF/X-4 for a press, its output intent the document's\n"
    "                    cmyk-profile; with --check, only check that it can. Dated by\n"
    "                    SOURCE_DATE_EPOCH when set, otherwise now\n"
    "  --font-dir DIR    Tinos-{Regular,Bold,Italic,BoldItalic}.ttf, the Tinos family for a\n"
    "                    document declaring no \\font; a document declaring any uses those\n"
    "                    alone. System fonts are never discovered\n"
    "  --math-font FILE  The release's maths face (STIX Two Math, an OpenType MATH font),\n"
    "                    added to the faces of a document holding maths; without it maths\n"
    "                    is refused where it stands\n"
    "  --release NAME    The Litryn release whose bundled data composes (default the build's\n"
    "                    newest): its default family's and maths face's bytes, which the\n"
    "                    files given must equal, and its hyphenation, shaping and line-\n"
    "                    breaking data. Never written in the document\n"
    "  --library-root DIR  Project directory each \\use, \\image and \\font path resolves\n"
    "                    in, never leaving it and following no symbolic link; default\n"
    "                    INPUT's directory\n"
    "  --evaluate        Authorize running Lua in the document and the libraries it uses;\n"
    "                    no file can grant it\n"
    "  --check           Compose and preflight without writing output\n"
    "  --json            Report as one JSON object on stdout\n"
    "  --explain         Say why paragraphs moved, broke or oversetted and which records\n"
    "                    supplied composition values, from what composition recorded\n"
    "  --expect-language N     Source-language version the document was written for\n"
    "  --expect-layout ID      Layout profile identity the proof was made with\n"
    "  --expect-resources HEX  Digest of pinned fonts, images and providers\n"
    "  --expect-build HEX      Digest of the exact build\n"
    "  --require-exact-proof   Refuse rather than warn when an identity differs; needs\n"
    "                    --expect-layout, --expect-resources and --expect-build\n"
    "\n"
    "svg writes one standalone page, so a longer document needs pdf. A .litryn-project\n"
    "INPUT carries its source, fonts, resources and libraries, each checked against its\n"
    "pinned identity, and takes no --font-dir or --library-root.\n"
    "Root text, Content and calls with no receiver are refused: text belongs in\n"
    "\\paginate{...}. Empty source has no story, page or\n"
    "frame: --check and facts report zero pages, and pdf or svg exit 8. Locations are\n"
    "line:column, both one-based, with columns counted in bytes.\n"
    "\n"
    "Exit status:\n"
    "  0  Success\n"
    "  1  Operational failure (input or output I/O, out of memory)\n"
    "  2  Usage or invalid configuration, including Lua without --evaluate,\n"
    "     OUTPUT naming an input, a malformed project and svg of several pages\n"
    "  3  Language or type refusal: syntax, lowering, evaluation, typography\n"
    "  4  Geometry or publication graph refusal\n"
    "  5  Missing dependency: font, image file, library; bytes differing from their pin;\n"
    "     an exact-proof identity differs\n"
    "  6  Work or capacity exhausted: search budget, page-number width, evaluation limits\n"
    "  7  Blocking preflight: overset, unplaced or overfull story; what PDF/X-4\n"
    "     cannot take\n"
    "  8  No pages: the document places nothing, and pdf and svg need a page\n";

#ifndef LITRYN_BUILD_INPUTS
#define LITRYN_BUILD_INPUTS "unknown"
#endif
#define PROVIDER_STRING(x) #x
#define PROVIDER_FLAG(x) PROVIDER_STRING(x)

typedef enum output_format
{
    FORMAT_NONE,
    FORMAT_PDF,
    FORMAT_SVG,
    FORMAT_FACTS
} output_format;

static const char *const format_names[] = {"none", "pdf", "svg", "facts"};

typedef struct options
{
    const char *input, *output, *font_dir, *library_root, *math_font, *release, *pdf_standard;
    output_format format;
    bool evaluate, check, json, explain, require_exact;
    const char *expect_language, *expect_layout, *expect_resources, *expect_build;
} options;

typedef struct quota
{
    size_t live, peak;
    bool limited;
} quota;

typedef struct diagnostic
{
    size_t line, column;                     /* Zero when the message has no source location. */
    char file[LITRYN_PUBLISHING_PATH_BYTES]; /* An included file's project path; "" for INPUT. */
    char message[480];
} diagnostic;

typedef struct job
{
    options o;
    quota memory;
    litryn_allocator allocator;
    diagnostic diagnostics[DIAGNOSTICS];
    size_t diagnostic_count;
    litryn_vector input;
    struct stat input_stat;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored; /* The book's composed result when INPUT includes files. */
    litryn_authored_result *lowered;  /* INPUT alone. */
    litryn_library_book book;
    litryn_font_opentype *fonts;
#if LITRYN_NATIVE_RASTER
    litryn_raster_image **resources; /* In digest order, grown as they load. */
    size_t resource_capacity;
#endif
    size_t resource_count;
    litryn_publishing *declared; /* Minimum graph: names stories and resources. */
    litryn_publication_compiled compiled;
    litryn_publication_compile_report report;
    litryn_document_request policy;
    litryn_native_preflight preflight;
    litryn_library_bank *libraries;
    litryn_project project;
    bool from_project;
    bool preflighted, wrote, source_hashed;
    size_t output_bytes;
    unsigned char source_digest[32], output_digest[32];
    unsigned char (*font_digests)[32]; /* One per face, sized to them (ROADMAP D11). */
    size_t font_digest_count;
    bool fonts_hashed;
    /* Which loaded faces are the release's (LANGUAGE_12 §7): the default family's four at the
     * start of font_digests, and the maths face's at math_digest (SIZE_MAX when none). */
    bool default_family;
    size_t math_digest;
    char resources_identity[65], build_identity[65];
    litryn_compatibility_report compatibility;
    bool compatibility_checked;
    litryn_vector explanations;
} job;

static bool font_digests_reserve(job *j, size_t count);

static void *allocate(void *user, size_t size, size_t alignment)
{
    quota *q = user;
    if (size > HOST_BYTES - q->live)
    {
        q->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    q->live += size;
    if (q->live > q->peak)
    {
        q->peak = q->live;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    quota *q = user;
    if (p)
    {
        q->live -= size;
        litryn_deallocate(litryn_allocator_system(), p, size, alignment);
    }
}

/* Lines end at LF, CR or CRLF, as in the language; columns count bytes. */
static void locate(const job *j, size_t offset, size_t *line, size_t *column)
{
    const unsigned char *bytes = j->input.data;
    const size_t end = offset < j->input.length ? offset : j->input.length;
    size_t start = 0;
    *line = 1;
    for (size_t i = 0; i < end; ++i)
    {
        if (bytes[i] == '\n' ||
            (bytes[i] == '\r' && (i + 1 == j->input.length || bytes[i + 1] != '\n')))
        {
            ++*line;
            start = i + 1;
        }
    }
    *column = end - start + 1;
}

/* An included file's path as INPUT's directory reaches it. */
static void included_path(const job *j, const char *path, char *out, size_t capacity)
{
    const char *slash = strrchr(j->o.input, '/');
    if (slash)
    {
        (void)snprintf(out, capacity, "%.*s/%s", (int)(slash - j->o.input), j->o.input, path);
    }
    else
    {
        (void)snprintf(out, capacity, "%s", path);
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 0)))
#endif
static void report_located(job *j, litryn_authored_origin origin, const char *format,
                           va_list arguments)
{
    diagnostic d = {0};
    (void)vsnprintf(d.message, sizeof(d.message), format, arguments);
    const litryn_library_include *file = litryn_library_book_file(&j->book, origin);
    if (file)
    {
        /* Its own bytes: never a position in INPUT. */
        char path[LITRYN_PUBLISHING_PATH_BYTES + 512];
        litryn_library_position(file->module, origin.start, &d.line, &d.column);
        (void)snprintf(d.file, sizeof(d.file), "%s", file->path);
        included_path(j, file->path, path, sizeof(path));
        fprintf(stderr, "%s:%zu:%zu: %s\n", path, d.line, d.column, d.message);
    }
    else if (origin.source_entry == 0 && origin.start != NO_OFFSET)
    {
        locate(j, origin.start, &d.line, &d.column);
        fprintf(stderr, "%s:%zu:%zu: %s\n", j->o.input, d.line, d.column, d.message);
    }
    else
    {
        fprintf(stderr, "litryn compile: %s\n", d.message);
    }
    if (j->diagnostic_count < DIAGNOSTICS)
    {
        j->diagnostics[j->diagnostic_count++] = d;
    }
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void report_at(job *j, size_t offset, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    report_located(j, (litryn_authored_origin){.start = offset}, format, arguments);
    va_end(arguments);
}

/* At an origin of the document, in whichever file holds it. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void report_in(job *j, litryn_authored_origin origin, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    report_located(j, origin, format, arguments);
    va_end(arguments);
}

static const char *format_extension(output_format format)
{
    return format == FORMAT_PDF ? ".pdf" : format == FORMAT_SVG ? ".svg" : ".ltf";
}

static bool has_extension(const char *path, const char *extension)
{
    const size_t n = strlen(path);
    const size_t m = strlen(extension);
    return n >= m && !strcmp(path + n - m, extension);
}

static output_format format_named(const char *name)
{
    for (size_t i = FORMAT_PDF; i <= FORMAT_FACTS; ++i)
    {
        if (!strcmp(name, format_names[i]))
        {
            return (output_format)i;
        }
    }
    return FORMAT_NONE;
}

static int usage_refusal(const char *message, const char *subject)
{
    fprintf(stderr, "litryn compile: %s%s%s\nTry: litryn compile --help\n", message,
            subject ? " " : "", subject ? subject : "");
    return EXIT_USAGE;
}

/* Returns -1 to continue; otherwise the process exit code. */
static int parse(int argc, char **argv, options *o)
{
    *o = (options){0};
    const char *format = NULL;
    for (int i = 0; i < argc; ++i)
    {
        const char *a = argv[i];
        const char **value = !strcmp(a, "-o")                   ? &o->output
                             : !strcmp(a, "--format")           ? &format
                             : !strcmp(a, "--pdf-standard")     ? &o->pdf_standard
                             : !strcmp(a, "--font-dir")         ? &o->font_dir
                             : !strcmp(a, "--math-font")        ? &o->math_font
                             : !strcmp(a, "--release")          ? &o->release
                             : !strcmp(a, "--library-root")     ? &o->library_root
                             : !strcmp(a, "--expect-language")  ? &o->expect_language
                             : !strcmp(a, "--expect-layout")    ? &o->expect_layout
                             : !strcmp(a, "--expect-resources") ? &o->expect_resources
                             : !strcmp(a, "--expect-build")     ? &o->expect_build
                                                                : NULL;
        if (!strcmp(a, "--help"))
        {
            fputs(help, stdout);
            return EXIT_DONE;
        }
        if (!strcmp(a, "--evaluate") || !strcmp(a, "--check") || !strcmp(a, "--json") ||
            !strcmp(a, "--explain") || !strcmp(a, "--require-exact-proof"))
        {
            bool *flag = !strcmp(a, "--explain") ? &o->explain
                         : a[2] == 'r'           ? &o->require_exact
                         : a[2] == 'e'           ? &o->evaluate
                         : a[2] == 'c'           ? &o->check
                                                 : &o->json;
            if (*flag)
            {
                return usage_refusal("duplicate option", a);
            }
            *flag = true;
            continue;
        }
        if (value)
        {
            if (i + 1 == argc || !argv[i + 1][0])
            {
                return usage_refusal("missing value for", a);
            }
            if (*value)
            {
                return usage_refusal("duplicate option", a);
            }
            *value = argv[++i];
            continue;
        }
        if (a[0] == '-' && a[1])
        {
            return usage_refusal("unknown option", a);
        }
        if (o->input)
        {
            return usage_refusal("more than one input:", a);
        }
        o->input = a;
    }
    if (!o->input)
    {
        return usage_refusal("no input document", NULL);
    }
    if (format)
    {
        o->format = format_named(format);
        if (o->format == FORMAT_NONE)
        {
            return usage_refusal("unknown format (use pdf, svg or facts):", format);
        }
    }
    if (!o->check && !o->output)
    {
        return usage_refusal("-o OUTPUT is required without --check", NULL);
    }
    if (o->release && !litryn_release_named(o->release))
    {
        fprintf(stderr,
                "litryn compile: unknown release %s: this build carries the data of release %s\n"
                "Try: litryn compile --help\n",
                o->release, litryn_release_current()->name);
        return EXIT_USAGE;
    }
    if (o->require_exact && (!o->expect_layout || !o->expect_resources || !o->expect_build))
    {
        return usage_refusal("--require-exact-proof needs --expect-layout, --expect-resources "
                             "and --expect-build",
                             NULL);
    }
    if (o->expect_language)
    {
        char *end = NULL;
        const unsigned long stated = strtoul(o->expect_language, &end, 10);
        if (!*o->expect_language || *end || !stated || stated > 1000000)
        {
            return usage_refusal("--expect-language takes a positive whole number:",
                                 o->expect_language);
        }
    }
    if (o->output && o->format == FORMAT_NONE)
    {
        static const output_format known[] = {FORMAT_PDF, FORMAT_SVG, FORMAT_FACTS};
        for (size_t k = 0; k < sizeof(known) / sizeof(known[0]); ++k)
        {
            const output_format f = known[k];
            if (has_extension(o->output, format_extension(f)))
            {
                o->format = f;
            }
        }
        if (o->format == FORMAT_NONE && !o->check)
        {
            return usage_refusal("cannot infer a format from the output name; use --format:",
                                 o->output);
        }
    }
    if (o->pdf_standard && strcmp(o->pdf_standard, "x4"))
    {
        return usage_refusal("unknown PDF standard (use x4):", o->pdf_standard);
    }
    if (o->pdf_standard && o->format != FORMAT_PDF && (o->output || o->format != FORMAT_NONE))
    {
        return usage_refusal("--pdf-standard needs pdf output", NULL);
    }
    return -1;
}

static bool project_input(const job *j)
{
    /* A renamed project must not compose its transport JSON as prose. */
    static const char transfer[] = "{\n  \"format\": \"litryn-project-transfer\"";
    return j->input.length >= sizeof(transfer) - 1 &&
           !memcmp(j->input.data, transfer, sizeof(transfer) - 1);
}

/* The project's own closure replaces every external input the options would name. */
static int read_project(job *j)
{
    const options *o = &j->o;
    if (o->font_dir || o->library_root)
    {
        report_at(j, NO_OFFSET,
                  "a project carries its own fonts, files and libraries; "
                  "omit --font-dir and --library-root");
        return EXIT_USAGE;
    }
    litryn_vector transport = {0};
    if (litryn_native_read_file(j->allocator, o->input, LITRYN_PROJECT_BYTES, &transport,
                                &j->input_stat) != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "cannot read %s", o->input);
        return EXIT_OPERATIONAL;
    }
    litryn_project_report report;
    litryn_result r =
        litryn_project_read(j->allocator, transport.data, transport.length, &j->project, &report);
    litryn_vector_destroy(&transport);
    if (r != LITRYN_OK)
    {
        return r == LITRYN_ERROR_OUT_OF_MEMORY ? EXIT_OPERATIONAL : EXIT_USAGE;
    }
    if (report.outcome != LITRYN_PROJECT_READ)
    {
        report_at(j, NO_OFFSET, "%s%s%s", report.message, report.subject[0] ? ": " : "",
                  report.subject);
        return report.outcome == LITRYN_PROJECT_IDENTITY ? EXIT_DEPENDENCY
               : report.outcome == LITRYN_PROJECT_LIMIT  ? EXIT_WORK
                                                         : EXIT_USAGE;
    }
    j->from_project = true;
    r = litryn_vector_init(&j->input, j->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&j->input, j->project.source->bytes, j->project.source->length);
    }
    for (size_t i = 0; r == LITRYN_OK && i < j->project.library_count; ++i)
    {
        const litryn_project_library *library = &j->project.libraries[i];
        r = litryn_library_bank_supply(j->libraries, library->path, library->entry->bytes,
                                       library->entry->length);
    }
    for (size_t i = 0; r == LITRYN_OK && i < j->project.asset_count; ++i)
    {
        const litryn_project_library *asset = &j->project.assets[i];
        r = litryn_library_bank_supply_asset(j->libraries, asset->path, asset->entry->bytes,
                                             asset->entry->length);
    }
    if (r != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    memcpy(j->source_digest, j->project.source->digest, sizeof(j->source_digest));
    j->source_hashed = true;
    if (o->output && litryn_host_same_file(&j->input_stat, o->output))
    {
        report_at(j, NO_OFFSET, "output would overwrite the input: %s", o->output);
        return EXIT_USAGE;
    }
    return EXIT_DONE;
}

static int read_input(job *j)
{
    struct stat st;
    if (stat(j->o.input, &st) != 0)
    {
        report_at(j, NO_OFFSET, "cannot read %s: %s", j->o.input, strerror(errno));
        return EXIT_OPERATIONAL;
    }
    if (!S_ISREG(st.st_mode))
    {
        report_at(j, NO_OFFSET, "input is not a regular file: %s", j->o.input);
        return EXIT_USAGE;
    }
    if (has_extension(j->o.input, ".litryn-project"))
    {
        return read_project(j);
    }
    if (litryn_native_read_file(j->allocator, j->o.input, LITRYN_PUBLICATION_SOURCE_BYTES,
                                &j->input, &j->input_stat) != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "cannot read %s", j->o.input);
        return EXIT_OPERATIONAL;
    }
    if (project_input(j))
    {
        report_at(j, NO_OFFSET, "a project needs the .litryn-project extension: %s", j->o.input);
        return EXIT_USAGE;
    }
    if (litryn_resource_digest(j->input.data, j->input.length, j->source_digest) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    j->source_hashed = true;
    if (j->o.output && litryn_host_same_file(&j->input_stat, j->o.output))
    {
        report_at(j, NO_OFFSET, "output would overwrite the input: %s", j->o.output);
        return EXIT_USAGE;
    }
    return EXIT_DONE;
}

static int operational(job *j, const char *stage, litryn_result r);

/* One component at a time: never leaves the root and follows no symbolic link, so a path
 * the language admitted cannot be redirected by what the directory holds. */
static litryn_result project_file(job *j, const char *path, size_t limit, litryn_vector *out,
                                  struct stat *found)
{
    const char *root = j->o.library_root;
    char directory[4096];
    if (!root)
    {
        const char *slash = strrchr(j->o.input, '/');
        const size_t n = slash ? (size_t)(slash - j->o.input) : 0;
        if (n >= sizeof(directory))
        {
            return LITRYN_ERROR_LIMIT;
        }
        memcpy(directory, j->o.input, n);
        directory[n] = 0;
        root = slash ? (n ? directory : "/") : ".";
    }
    char walked[4096 + LITRYN_PUBLISHING_PATH_BYTES];
    int n = snprintf(walked, sizeof(walked), "%s", root);
    if (n < 0 || (size_t)n >= sizeof(walked) - LITRYN_PUBLISHING_PATH_BYTES)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t at = (size_t)n;
    for (const char *segment = path;;)
    {
        const char *end = strchr(segment, '/');
        const size_t length = end ? (size_t)(end - segment) : strlen(segment);
        walked[at++] = '/';
        memcpy(walked + at, segment, length);
        at += length;
        walked[at] = 0;
        struct stat st;
        if (lstat(walked, &st) != 0 || S_ISLNK(st.st_mode) ||
            !(end ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!end)
        {
            break;
        }
        segment = end + 1;
    }
    return litryn_native_read_file(j->allocator, walked, limit, out, found);
}

static int dependency_refusal(job *j, const litryn_publishing_dependency *d,
                              litryn_authored_origin origin);

/* The files INPUT includes, composed with it into one authored result (LANGUAGE_12 §7,
 * Includes); a refusal is reported where it stands. */
static int compose_book(job *j, litryn_publishing_report *refusal)
{
    const litryn_result r =
        litryn_library_book_compose(j->allocator, j->source, j->syntax, (litryn_source_id){11103},
                                    j->lowered, j->libraries, NULL, NULL, &j->book, refusal);
    if (r != LITRYN_OK)
    {
        return operational(j, "composing the included files", r);
    }
    j->authored = j->book.authored ? j->book.authored : j->lowered;
    return EXIT_DONE;
}

static int book_refusal(job *j, const litryn_publishing_report *refusal)
{
    if (refusal->outcome == LITRYN_PUBLISHING_DEPENDENCY)
    {
        return dependency_refusal(j, &refusal->dependency, refusal->origin);
    }
    report_in(j, refusal->origin, "%s", litryn_publishing_hint_message(refusal->hint));
    return EXIT_LANGUAGE;
}

/* The graph says what is missing: each round reads exactly one file an \\include, a \\use, an
 * \\image or a \\font could not resolve. Each names a path in one of the files, so their lengths
 * bound the rounds. */
static int load_libraries(job *j)
{
    for (size_t round = 0;; ++round)
    {
        size_t bound = litryn_source_length(j->source);
        for (size_t i = 0; i < j->book.count; ++i)
        {
            bound +=
                litryn_source_length(litryn_library_module_view(j->book.files[i].module).source);
        }
        if (round > bound)
        {
            return EXIT_DONE;
        }
        litryn_publishing_report graph = {0};
        if (!j->book.authored)
        {
            const int composed = compose_book(j, &graph);
            if (composed != EXIT_DONE)
            {
                return composed;
            }
        }
        if (graph.outcome == LITRYN_PUBLISHING_READY)
        {
            const litryn_result r =
                litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103},
                                     j->authored, NULL, j->libraries, j->o.evaluate, &graph);
            if (r != LITRYN_OK)
            {
                return operational(j, "the publication graph", r);
            }
            litryn_publishing_destroy(graph.result);
        }
        else if (graph.outcome != LITRYN_PUBLISHING_DEPENDENCY ||
                 graph.dependency.kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING || j->from_project)
        {
            return book_refusal(j, &graph);
        }
        if (graph.outcome != LITRYN_PUBLISHING_DEPENDENCY ||
            graph.dependency.kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING || j->from_project)
        {
            return EXIT_DONE; /* The route reports anything else with its other refusals. */
        }
        const bool asset = graph.dependency.asset;
        const char *const what = graph.dependency.include ? "included file"
                                 : asset                  ? "file"
                                                          : "library";
        litryn_vector bytes = {0};
        struct stat st;
        const litryn_result read = project_file(j, graph.dependency.path, SIZE_MAX, &bytes, &st);
        if (read != LITRYN_OK)
        {
            report_in(j, graph.origin,
                      "missing %s: cannot read %s inside the project without following a symbolic "
                      "link",
                      what, graph.dependency.path);
            return EXIT_DEPENDENCY;
        }
        if (j->o.output && litryn_host_same_file(&st, j->o.output))
        {
            litryn_vector_destroy(&bytes);
            report_at(j, NO_OFFSET, "output would overwrite a %s: %s", what, j->o.output);
            return EXIT_USAGE;
        }
        const litryn_result supplied =
            asset ? litryn_library_bank_supply_asset(j->libraries, graph.dependency.path,
                                                     bytes.data, bytes.length)
                  : litryn_library_bank_supply(j->libraries, graph.dependency.path, bytes.data,
                                               bytes.length);
        litryn_vector_destroy(&bytes);
        if (supplied != LITRYN_OK)
        {
            return operational(j, asset ? "reading a project file" : "reading a library", supplied);
        }
    }
}

/* A document declaring a \\font uses declared faces alone, on every host and route: what composes
 * cannot depend on what else a directory or a project happens to hold. */
static int load_declared_fonts(job *j, const litryn_publishing_view *view)
{
    size_t failed = SIZE_MAX;
    const litryn_result r =
        litryn_publication_declared_fonts(j->allocator, 1, view, j->libraries, &failed, &j->fonts);
    if (r == LITRYN_ERROR_OUT_OF_MEMORY || r == LITRYN_ERROR_LIMIT)
    {
        return operational(j, "loading fonts", r);
    }
    if (r != LITRYN_OK)
    {
        const litryn_publishing_font *f = failed < view->font_count ? view->fonts + failed : NULL;
        report_in(j, f ? f->whole : (litryn_authored_origin){.start = NO_OFFSET},
                  "font refused: %s is not a usable font file", f ? f->path : "a declared face");
        return EXIT_DEPENDENCY;
    }
    if (!font_digests_reserve(j, view->font_count))
    {
        report_at(j, NO_OFFSET, "font refused: out of memory");
        return EXIT_DEPENDENCY;
    }
    for (size_t i = 0; i < view->font_count; ++i)
    {
        memcpy(j->font_digests[i], view->fonts[i].digest, 32);
    }
    j->fonts_hashed = true;
    return EXIT_DONE;
}

/* The release's maths face (LANGUAGE_12 §7) joins the faces of a document holding maths, after
 * them, so every other document's faces and output stay what they were. */
static bool lua_command(const job *j, litryn_authored_handle node, litryn_authored_node_info info);
static int library_lua(job *j, bool *out);

/* The release's maths face, when the document sets maths: written in it, or possibly generated
 * by Lua it runs (`doc.math`, `doc.equation`), its own or a library's. */
static int load_math_font(job *j)
{
    if (!j->o.math_font || !j->fonts)
    {
        return EXIT_DONE;
    }
    bool math = false;
    const size_t count = litryn_authored_result_node_count(j->authored);
    for (size_t i = 0; i < count && !math; ++i)
    {
        litryn_authored_node_info info;
        const litryn_authored_handle h = {(litryn_u32)i};
        litryn_authored_construct_info construct = {0};
        if (litryn_authored_result_node(j->authored, h, &info) != LITRYN_OK)
        {
            continue;
        }
        math = info.kind == LITRYN_AUTHORED_MATH ||
               (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                litryn_authored_result_construct(j->authored, h, &construct) == LITRYN_OK &&
                construct.core_form == LITRYN_AUTHORED_CORE_EQUATION) ||
               (j->o.evaluate && (info.kind == LITRYN_AUTHORED_LUA || lua_command(j, h, info)));
    }
    if (!math && j->o.evaluate)
    {
        const int status = library_lua(j, &math);
        if (status != EXIT_DONE)
        {
            return status;
        }
    }
    if (!math)
    {
        return EXIT_DONE;
    }
    litryn_vector bytes = {0};
    struct stat ignored;
    litryn_result r =
        litryn_native_read_file(j->allocator, j->o.math_font, HOST_BYTES, &bytes, &ignored);
    if (r != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "missing font: cannot read %s", j->o.math_font);
        return EXIT_DEPENDENCY;
    }
    /* The maths face is part of the resources identity, after the faces before it. */
    unsigned char digest[32];
    r = litryn_resource_digest(bytes.data, bytes.length, digest);
    const size_t before = j->font_digest_count;
    unsigned char (*kept)[32] = NULL;
    if (r == LITRYN_OK && before)
    {
        r = litryn_allocate(j->allocator, before * 32, 1, (void **)&kept);
        if (r == LITRYN_OK)
        {
            memcpy(kept, j->font_digests, before * 32);
        }
    }
    if (r == LITRYN_OK && !font_digests_reserve(j, before + 1))
    {
        r = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (r == LITRYN_OK)
    {
        if (before)
        {
            memcpy(j->font_digests, kept, before * 32);
        }
        memcpy(j->font_digests[before], digest, 32);
        j->math_digest = before;
    }
    if (kept)
    {
        litryn_deallocate(j->allocator, kept, before * 32, 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return operational(j, "loading the maths font", r);
    }
    litryn_font_opentype *with = NULL;
    r = litryn_font_opentype_with_math(
        j->allocator, litryn_font_resources_namespace(litryn_font_opentype_resources(j->fonts)),
        j->fonts, (litryn_font_resource){.bytes = bytes.data, .length = bytes.length}, &with);
    litryn_vector_destroy(&bytes);
    if (r != LITRYN_OK)
    {
        report_at(j, NO_OFFSET, "maths font refused from %s: %s", j->o.math_font,
                  litryn_result_string(r));
        return EXIT_DEPENDENCY;
    }
    litryn_font_opentype_destroy(j->fonts);
    j->fonts = with;
    return EXIT_DONE;
}

static int load_fonts(job *j)
{
    static const char *const faces[LITRYN_PUBLICATION_FAMILY_FACES] = {"Regular", "Bold", "Italic",
                                                                       "BoldItalic"};
    litryn_publishing_report declared = {0};
    const litryn_result built =
        litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103}, j->authored, NULL,
                             j->libraries, j->o.evaluate, &declared);
    if (built != LITRYN_OK)
    {
        return operational(j, "the publication graph", built);
    }
    litryn_publishing_view view = {0};
    if (declared.result && litryn_publishing_get(declared.result, &view) != LITRYN_OK)
    {
        litryn_publishing_destroy(declared.result);
        return EXIT_OPERATIONAL;
    }
    if (view.font_count)
    {
        const int status = load_declared_fonts(j, &view);
        litryn_publishing_destroy(declared.result);
        return status;
    }
    litryn_publishing_destroy(declared.result);
    if (!font_digests_reserve(j, LITRYN_PUBLICATION_FAMILY_FACES))
    {
        report_at(j, NO_OFFSET, "font refused: out of memory");
        return EXIT_DEPENDENCY;
    }
    const char *const family = LITRYN_PUBLICATION_BASELINE_FAMILY;
    if (!j->from_project && !j->o.font_dir)
    {
        /* A graph that refuses reports itself on the route, before anything needs a font. */
        if (declared.outcome != LITRYN_PUBLISHING_READY)
        {
            font_digests_reserve(j, 0);
            return EXIT_DONE;
        }
        report_at(j, NO_OFFSET,
                  "this document declares no \\font: declare its faces, or pass --font-dir; "
                  "system fonts are never discovered");
        return EXIT_USAGE;
    }
    if (j->from_project)
    {
        litryn_font_resource resources[LITRYN_PUBLICATION_FAMILY_FACES];
        for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES; ++i)
        {
            resources[i] = (litryn_font_resource){.bytes = j->project.fonts[i]->bytes,
                                                  .length = j->project.fonts[i]->length};
        }
        const litryn_result fonts = litryn_font_opentype_create(
            j->allocator, 1, family, strlen(family), resources,
            (litryn_font_resource_limits){LITRYN_PUBLICATION_FAMILY_FACES, SIZE_MAX, SIZE_MAX},
            &j->fonts);
        if (fonts != LITRYN_OK)
        {
            report_at(j, NO_OFFSET, "the project's font family is refused: %s",
                      litryn_result_string(fonts));
            return EXIT_DEPENDENCY;
        }
        /* The project's pinned face bytes are the resources identity, as for a directory. */
        j->fonts_hashed = true;
        j->default_family = true;
        for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES && j->fonts_hashed; ++i)
        {
            j->fonts_hashed =
                litryn_resource_digest(j->project.fonts[i]->bytes, j->project.fonts[i]->length,
                                       j->font_digests[i]) == LITRYN_OK;
        }
        return EXIT_DONE;
    }
    char names[LITRYN_PUBLICATION_FAMILY_FACES][4096];
    const char *paths[LITRYN_PUBLICATION_FAMILY_FACES];
    for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES; ++i)
    {
        const int n =
            snprintf(names[i], sizeof(names[i]), "%s/Tinos-%s.ttf", j->o.font_dir, faces[i]);
        if (n < 0 || (size_t)n >= sizeof(names[i]))
        {
            report_at(j, NO_OFFSET, "font directory path is too long: %s", j->o.font_dir);
            return EXIT_USAGE;
        }
        paths[i] = names[i];
        struct stat st;
        if (j->o.output && stat(names[i], &st) == 0 && litryn_host_same_file(&st, j->o.output))
        {
            report_at(j, NO_OFFSET, "output would overwrite a font: %s", j->o.output);
            return EXIT_USAGE;
        }
    }
    size_t failed = SIZE_MAX;
    const litryn_result r =
        litryn_publication_fonts(j->allocator, family, paths, &failed, &j->fonts);
    if (r == LITRYN_OK)
    {
        /* Pinned face bytes are part of the resources identity, as loaded. */
        j->fonts_hashed = true;
        j->default_family = true;
        for (size_t i = 0; i < LITRYN_PUBLICATION_FAMILY_FACES && j->fonts_hashed; ++i)
        {
            litryn_vector bytes = {0};
            struct stat ignored;
            j->fonts_hashed =
                litryn_native_read_file(j->allocator, names[i], HOST_BYTES, &bytes, &ignored) ==
                    LITRYN_OK &&
                litryn_resource_digest(bytes.data, bytes.length, j->font_digests[i]) == LITRYN_OK;
            litryn_vector_destroy(&bytes);
        }
        return EXIT_DONE;
    }
    if (failed != SIZE_MAX)
    {
        report_at(j, NO_OFFSET, "missing font: cannot read %s", names[failed]);
    }
    else
    {
        report_at(j, NO_OFFSET, "font family %s refused from %s: %s", family, j->o.font_dir,
                  litryn_result_string(r));
    }
    return EXIT_DEPENDENCY;
}

#if LITRYN_NATIVE_RASTER
/* Where the document first names `path` as a String, the image naming its file; NO_OFFSET when
 * it does not (a library's, or a path written with escapes). */
static size_t named_at(const job *j, const char *path)
{
    const size_t n = strlen(path);
    const char *text = j->input.data;
    for (size_t i = 0; text && i + n + 2 <= j->input.length; ++i)
    {
        if (text[i] == '"' && !memcmp(text + i + 1, path, n) && text[i + n + 1] == '"')
        {
            return i;
        }
    }
    return NO_OFFSET;
}

/* Why the PDF reader refused a file's structure, for its message (a page's own refusals are the
 * graph's, located at the image). */
static const char *pdf_reason(litryn_pdf_refusal why, litryn_result r)
{
    switch (why)
    {
        case LITRYN_PDF_MALFORMED:
            return "the PDF's structure does not read (no repair is attempted)";
        case LITRYN_PDF_ENCRYPTED:
            return "the PDF is encrypted: save it again without encryption";
        case LITRYN_PDF_BOUND:
            return "the PDF needs more memory or nesting than a placed page is given";
        default:
            break;
    }
    return litryn_result_string(r);
}

/* Why the reader refused an SVG, for its message. */
static const char *svg_reason(litryn_svg_refusal why, litryn_result r)
{
    static const char *const reasons[] = {
        NULL,
        "the SVG does not read: its XML, a value, a reference inside it, or its root",
        "the SVG has a script or an event attribute",
        "the SVG refers to something outside itself",
        "the SVG embeds an image or foreign content",
        "the SVG uses a filter or a mask",
        "the SVG uses a style sheet",
        "the SVG is animated",
        "the SVG has text: convert it to outlines",
        "the SVG uses what a placed SVG does not draw",
        "the SVG gives no size",
        "the SVG is past what a placed SVG reads"};
    return why > LITRYN_SVG_ADMITTED && why <= LITRYN_SVG_BOUND ? reasons[why]
                                                                : litryn_result_string(r);
}

/* Why the reader refused a PDF or SVG, or the problem a PNG, JPEG or TIFF is, for its message. */
static const char *image_reason(litryn_raster_refusal refusal, litryn_result r)
{
    if (refusal.svg != LITRYN_SVG_ADMITTED)
    {
        return svg_reason(refusal.svg, r);
    }
    if (refusal.pdf != LITRYN_PDF_ADMITTED)
    {
        return pdf_reason(refusal.pdf, r);
    }
    const litryn_publishing_hint hint = litryn_publication_image_hint(refusal, r);
    return hint != LITRYN_PUBLISHING_HINT_NONE ? litryn_publishing_hint_message(hint)
                                               : litryn_result_string(r);
}

/* One located image file, decoded. Two paths can hold the same bytes: they paint as one. */
static int resource_add(job *j, const unsigned char *bytes, size_t length, const char *name)
{
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why = {.jpeg = LITRYN_JPEG_ADMITTED,
                                 .pdf = LITRYN_PDF_ADMITTED,
                                 .svg = LITRYN_SVG_ADMITTED,
                                 .png = LITRYN_PNG_ADMITTED,
                                 .tiff = LITRYN_TIFF_ADMITTED,
                                 .colour = LITRYN_IMAGE_COLOUR_ADMITTED};
    const litryn_result r = litryn_raster_image_create(
        j->allocator, bytes, length, litryn_publication_resource_limits(), NULL, &image, &why);
    if (r != LITRYN_OK)
    {
        report_at(j, named_at(j, name), "image file refused: %s: %s", name, image_reason(why, r));
        return EXIT_DEPENDENCY;
    }
    const litryn_raster_view view = litryn_raster_image_view(image);
    for (size_t k = 0; k < j->resource_count; ++k)
    {
        if (!memcmp(litryn_raster_image_view(j->resources[k]).digest, view.digest, 32))
        {
            litryn_raster_image_destroy(image);
            return EXIT_DONE;
        }
    }
    if (j->resource_count == j->resource_capacity)
    {
        const size_t grown = j->resource_capacity ? j->resource_capacity * 2 : 8;
        litryn_raster_image **next = NULL;
        if (j->resource_capacity > SIZE_MAX / 2 / sizeof(*next) ||
            litryn_allocate(j->allocator, grown * sizeof(*next), _Alignof(litryn_raster_image *),
                            (void **)&next) != LITRYN_OK)
        {
            litryn_raster_image_destroy(image);
            report_at(j, NO_OFFSET, "image file refused: %s: out of memory", name);
            return EXIT_DEPENDENCY;
        }
        if (j->resource_count)
        {
            memcpy(next, j->resources, j->resource_count * sizeof(*next));
            litryn_deallocate(j->allocator, j->resources, j->resource_capacity * sizeof(*next),
                              _Alignof(litryn_raster_image *));
        }
        j->resources = next;
        j->resource_capacity = grown;
    }
    /* In digest order, so the resources identity does not depend on how they arrived. */
    size_t at = j->resource_count++;
    while (at && memcmp(litryn_raster_image_view(j->resources[at - 1]).digest, view.digest, 32) > 0)
    {
        j->resources[at] = j->resources[at - 1];
        --at;
    }
    j->resources[at] = image;
    return EXIT_DONE;
}
#endif

/* The image files the graph's images located, in this project or directory, decoded for paint. */
static int load_resources(job *j)
{
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; i < litryn_library_bank_asset_count(j->libraries); ++i)
    {
        const litryn_library_asset asset = litryn_library_bank_asset_at(j->libraries, i);
        if (litryn_resource_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
        {
            const int status = resource_add(j, asset.bytes, asset.length, asset.path);
            if (status != EXIT_DONE)
            {
                return status;
            }
            /* Its alpha outline, for `wrap: outline` (two paths may share one decode). */
            for (size_t k = 0; k < j->resource_count; ++k)
            {
                if (!memcmp(litryn_raster_image_view(j->resources[k]).digest, asset.digest, 32))
                {
                    size_t rows = 0;
                    const uint32_t *outline = litryn_publication_outline(j->resources[k], &rows);
                    const litryn_result r = outline ? litryn_library_bank_supply_outline(
                                                          j->libraries, asset.path, outline, rows)
                                                    : LITRYN_OK;
                    if (r != LITRYN_OK)
                    {
                        return operational(j, "reading an image's outline", r);
                    }
                    break;
                }
            }
        }
    }
#else
    (void)j;
#endif
    return EXIT_DONE;
}

static int operational(job *j, const char *stage, litryn_result r)
{
    if (j->memory.limited || r == LITRYN_ERROR_LIMIT)
    {
        report_at(j, NO_OFFSET, "%s exhausted its capacity", stage);
        return EXIT_WORK;
    }
    report_at(j, NO_OFFSET, "%s failed: %s", stage, litryn_result_string(r));
    return EXIT_OPERATIONAL;
}

static const char *syntax_message(litryn_syntax_diagnostic_code code)
{
    switch (code)
    {
        case LITRYN_SYNTAX_DIAG_MISSING:
            return "incomplete syntax: an expected delimiter or value is missing";
        case LITRYN_SYNTAX_DIAG_UNEXPECTED:
            return "unexpected syntax";
        case LITRYN_SYNTAX_DIAG_STRING_ESCAPE:
            return "invalid string escape";
        case LITRYN_SYNTAX_DIAG_STRING_BYTE:
            return "invalid byte in a string";
        case LITRYN_SYNTAX_DIAG_NESTING:
            return "nesting is too deep";
        case LITRYN_SYNTAX_DIAG_PROSE_ESCAPE:
            return "invalid escape in prose";
        case LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL:
            return "unterminated literal group";
        case LITRYN_SYNTAX_DIAG_SPACE_KIND:
            return "a space is thin, hair, em, en or figure";
        case LITRYN_SYNTAX_DIAG_CONTENT_COUNT:
            return "this command takes no body: an empty {} after it only ends its name";
        case LITRYN_SYNTAX_DIAG_EMPTY_OPTIONS:
            return "empty parentheses: write the command without them, or end it with {}";
        case LITRYN_SYNTAX_DIAG_BARE_GROUP:
            return "braces open no command's body here: \\{ and \\} write braces, and a "
                   "command takes the text it formats as its body";
        case LITRYN_SYNTAX_DIAG_CONTENT_VALUE:
            return "an option value is not text in braces: a command takes one body, and [[...]] "
                   "writes literal text";
        case LITRYN_SYNTAX_DIAG_OPERATOR_SPACING:
            return "a + or - between two values needs a space on each side, as in a - 5mm; a "
                   "sign is written against its number, as in -5mm";
        default:
            return litryn_syntax_diagnostic_name(code);
    }
}

static int frontend(job *j)
{
    litryn_result r =
        litryn_source_create(j->allocator, j->input.data, j->input.length, &j->source);
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_create(j->allocator, &j->tokens);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(j->allocator, &j->syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(j->tokens, j->source, litryn_source_revision(j->source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(j->syntax, j->source, j->tokens,
                                     litryn_source_revision(j->source));
    }
    if (r != LITRYN_OK)
    {
        return operational(j, "parsing", r);
    }
    const size_t problems = litryn_syntax_tree_diagnostic_count(j->syntax);
    size_t previous_start = SIZE_MAX;
    litryn_syntax_diagnostic_code previous_code = LITRYN_SYNTAX_DIAG_MISSING;
    for (size_t i = 0; i < problems; ++i)
    {
        litryn_syntax_diagnostic d;
        if (litryn_syntax_tree_diagnostic(j->syntax, i, &d) == LITRYN_OK &&
            (d.start != previous_start || d.code != previous_code))
        {
            report_at(j, d.start, "%s", syntax_message(d.code));
            previous_start = d.start;
            previous_code = d.code;
        }
    }
    if (problems)
    {
        return EXIT_LANGUAGE;
    }
    r = litryn_authored_lower_full(j->allocator, j->source, j->syntax, (litryn_source_id){11103},
                                   &j->lowered);
    j->authored = j->lowered;
    return r == LITRYN_OK ? EXIT_DONE : operational(j, "lowering", r);
}

/* A \\command declaration whose braces hold Lua. */
static bool lua_command(const job *j, litryn_authored_handle node, litryn_authored_node_info info)
{
    bool declaration = false;
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        litryn_command_manifest_is_declaration(j->source, (litryn_source_id){11103}, j->authored,
                                               node, &declaration) != LITRYN_OK ||
        !declaration)
    {
        return false;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        if (litryn_authored_result_origin(j->authored, node, i, &origin) == LITRYN_OK &&
            origin.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY)
        {
            return true;
        }
    }
    return false;
}

/* Whether a library the document uses holds Lua (its setup or a command's body). */
static int library_lua(job *j, bool *out)
{
    *out = false;
    litryn_publishing_report graph = {0};
    const litryn_result r =
        litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103}, j->authored, NULL,
                             j->libraries, j->o.evaluate, &graph);
    if (r != LITRYN_OK)
    {
        return operational(j, "the publication graph", r);
    }
    litryn_publishing_view view = {0};
    if (graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.use_count && !*out; ++i)
        {
            const litryn_library_view library = litryn_library_module_view(view.uses[i].module);
            *out = litryn_authored_handle_is_valid(library.setup) ||
                   litryn_command_manifest_has_lua(library.manifest);
        }
    }
    litryn_publishing_destroy(graph.result);
    return EXIT_DONE;
}

/* Lua anywhere in the document needs the caller's authorization. Nothing the
 * document says can grant it, and parsing and lowering have executed nothing. */
static int trust_gate(job *j)
{
    if (j->o.evaluate)
    {
        return EXIT_DONE;
    }
    /* Reported at the first Lua in the source. */
    const size_t count = litryn_authored_result_node_count(j->authored);
    /* Any file of a book: the first in file order (entry), then in its bytes. */
    litryn_authored_origin first = {.source_entry = UINT32_MAX, .start = SIZE_MAX};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(j->authored, node, &info) == LITRYN_OK &&
            (info.kind == LITRYN_AUTHORED_LUA || lua_command(j, node, info)))
        {
            litryn_authored_origin origin = {0};
            (void)litryn_authored_result_origin(j->authored, node, 0, &origin);
            if (origin.source_entry < first.source_entry ||
                (origin.source_entry == first.source_entry && origin.start < first.start))
            {
                first = origin;
            }
        }
    }
    if (first.source_entry != UINT32_MAX)
    {
        report_in(j, first, "document contains Lua; pass --evaluate to authorize running it");
        return EXIT_USAGE;
    }
    /* One grant covers the closure: a used library's Lua runs with the document's. */
    litryn_publishing_report graph = {0};
    const litryn_result r =
        litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103}, j->authored, NULL,
                             j->libraries, j->o.evaluate, &graph);
    if (r != LITRYN_OK)
    {
        return operational(j, "the publication graph", r);
    }
    litryn_publishing_view view = {0};
    int status = EXIT_DONE;
    if (graph.outcome != LITRYN_PUBLISHING_READY && graph.hint == LITRYN_PUBLISHING_HINT_LUA_TRUST)
    {
        /* An option's value comes from a used library's Lua (LANGUAGE_12 §9a), unrun so far. */
        report_in(j, graph.origin,
                  "this value comes from a library's Lua; pass --evaluate to authorize running it");
        status = EXIT_USAGE;
    }
    if (graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.use_count && status == EXIT_DONE; ++i)
        {
            const litryn_library_view library = litryn_library_module_view(view.uses[i].module);
            if (litryn_authored_handle_is_valid(library.setup) ||
                litryn_command_manifest_has_lua(library.manifest))
            {
                report_in(j, view.uses[i].declaration,
                          "library %s contains Lua; pass --evaluate to authorize running it",
                          view.uses[i].library);
                status = EXIT_USAGE;
            }
        }
    }
    litryn_publishing_destroy(graph.result);
    return status;
}

/* The minimum graph the route names stories by. Every image's file was located by the graph and
 * decoded by load_resources; a build without the image provider says so at the image. */
static int graph_declared(job *j)
{
    litryn_publishing_report graph = {0};
    const litryn_result r =
        litryn_preview_graph(j->allocator, j->source, (litryn_source_id){11103}, j->authored, NULL,
                             j->libraries, j->o.evaluate, &graph);
    if (r != LITRYN_OK)
    {
        return operational(j, "the publication graph", r);
    }
    j->declared = graph.result;
    if (graph.outcome != LITRYN_PUBLISHING_READY)
    {
        return EXIT_DONE; /* The route reports this with the rest of its refusals. */
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(graph.result, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    /* Warnings never block (LANGUAGE_12 §12): each is said where it stands, and output goes on. */
    for (size_t i = 0; i < view.warning_count; ++i)
    {
        report_in(j, view.warnings[i].origin, "warning: %s",
                  litryn_publishing_warning_message(view.warnings[i].kind));
    }
#if LITRYN_NATIVE_RASTER
    (void)view;
    return EXIT_DONE;
#else
    for (size_t i = 0; i < view.image_count; ++i)
    {
        report_in(j, view.images[i].whole,
                  "this build has no image provider: this image cannot paint");
    }
    return view.image_count ? EXIT_DEPENDENCY : EXIT_DONE;
#endif
}

/* Library file and offset rather than a document one: its own bytes own the problem. */
static int dependency_refusal(job *j, const litryn_publishing_dependency *d,
                              litryn_authored_origin origin)
{
    switch (d->kind)
    {
        case LITRYN_PUBLISHING_DEPENDENCY_LIBRARY:
            report_in(j, origin, "library %s:%zu:%zu: %s", d->path, d->line, d->column, d->message);
            return EXIT_LANGUAGE;
        case LITRYN_PUBLISHING_DEPENDENCY_INCLUDED:
        {
            /* Its own syntax problem, in its own bytes: the first, as INPUT's are reported. */
            const litryn_library_module *m = litryn_library_bank_find(j->libraries, d->path);
            litryn_syntax_diagnostic first;
            const char *message =
                m && litryn_syntax_tree_diagnostic(litryn_library_module_view(m).syntax, 0,
                                                   &first) == LITRYN_OK
                    ? syntax_message(first.code)
                    : d->message;
            char path[LITRYN_PUBLISHING_PATH_BYTES + 512];
            included_path(j, d->path, path, sizeof(path));
            diagnostic located = {.line = d->line, .column = d->column};
            (void)snprintf(located.file, sizeof(located.file), "%s", d->path);
            /* A cycle names its files: "a.litryn > b.litryn > a.litryn". */
            (void)snprintf(located.message, sizeof(located.message), "%s%s%s%s", message,
                           d->chain[0] ? " (" : "", d->chain, d->chain[0] ? ")" : "");
            fprintf(stderr, "%s:%zu:%zu: %s\n", path, d->line, d->column, located.message);
            if (j->diagnostic_count < DIAGNOSTICS)
            {
                j->diagnostics[j->diagnostic_count++] = located;
            }
            (void)origin;
            return EXIT_LANGUAGE;
        }
        case LITRYN_PUBLISHING_DEPENDENCY_PATH:
            report_in(j, origin, "%s",
                      litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_LIBRARY_PATH));
            return EXIT_LANGUAGE;
        case LITRYN_PUBLISHING_DEPENDENCY_PIN:
            report_in(j, origin, "%s %s: %s", d->asset ? "file" : "library", d->path,
                      d->asset
                          ? "these bytes differ from the sha256 pinned here"
                          : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_LIBRARY_PIN));
            return EXIT_DEPENDENCY;
        default:
            report_in(j, origin, "missing %s: %s",
                      d->include ? "included file"
                      : d->asset ? "file"
                                 : "library",
                      d->path);
            return EXIT_DEPENDENCY;
    }
}

static const char *graph_refusal(litryn_publishing_outcome outcome)
{
    static const char *const names[] = {"ready",
                                        "malformed publication declaration",
                                        "unsupported publication declaration",
                                        "duplicate publication identifier",
                                        "reference to an undeclared publication object",
                                        "cycle among publication declarations",
                                        "invalid publication geometry",
                                        "unresolved library"};
    return (size_t)outcome < sizeof(names) / sizeof(names[0]) ? names[outcome]
                                                              : "refused publication graph";
}

/* Malformed declarations are language refusals; well-formed ones that cannot form
 * a graph or fit its geometry are graph refusals. */
static int graph_exit(litryn_publishing_outcome outcome)
{
    return outcome == LITRYN_PUBLISHING_STRUCTURE || outcome == LITRYN_PUBLISHING_UNSUPPORTED
               ? EXIT_LANGUAGE
               : EXIT_GEOMETRY;
}

static const char *document_limit_name(litryn_document_limit limit)
{
    static const char *const names[] = {"unspecified",   "storage",     "payload",  "instruction",
                                        "native",        "table",       "registry", "binding",
                                        "content graph", "content flow"};
    return (size_t)limit < sizeof(names) / sizeof(names[0]) ? names[limit] : "unspecified";
}

static const char *lowering_message(litryn_u32 code)
{
    switch (code)
    {
        case LITRYN_AUTHORED_LOWERING_DOCUMENT_WRONG_SITE:
            return "\\document is not at the document root";
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT:
            return "conflicting document configuration";
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_ARGUMENT:
            return "invalid document configuration argument";
        case LITRYN_AUTHORED_LOWERING_CONFIGURATION_DUPLICATE:
            return "duplicate document configuration argument";
        case LITRYN_AUTHORED_LOWERING_STYLE_ARGUMENT:
            return "invalid style argument";
        case LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE:
            return "duplicate style argument";
        case LITRYN_AUTHORED_LOWERING_SHAPE:
            return "this command does not accept that form";
        case LITRYN_AUTHORED_LOWERING_HEADING_SITE:
            return "a heading must be the only visible content of its paragraph";
        case LITRYN_AUTHORED_LOWERING_LISTING_SITE:
            return "a listing stands in a paragraph's text or among its blocks, not inside a "
                   "formatting command";
        case LITRYN_AUTHORED_LOWERING_ROW_BLANK_LINE:
            return "only `|` separates a row's cells: a cell of paragraphs is written \\cell{...}";
        default:
            return "the command is not valid here";
    }
}

/* Lowering issues explain a refusal; on their own they decide nothing here. */
static void report_lowering(job *j)
{
    const size_t count = litryn_authored_result_node_count(j->authored);
    for (size_t i = 0; i < count && j->diagnostic_count < DIAGNOSTICS; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(j->authored, node, &info) != LITRYN_OK)
        {
            continue;
        }
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            if (litryn_authored_result_issue(j->authored, node, k, &issue) == LITRYN_OK &&
                issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin)
            {
                report_in(j, issue.origin, "%s", lowering_message(issue.code));
            }
        }
    }
}

static size_t command_name_length(const job *j, size_t start)
{
    const unsigned char *bytes = j->input.data;
    size_t n = start < j->input.length && bytes[start] == '\\' ? 1 : 0;
    while (start + n < j->input.length && n < 64)
    {
        const unsigned char c = bytes[start + n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.' || c >= 0x80))
        {
            break;
        }
        ++n;
    }
    return n;
}

static int document_refusal(job *j, const litryn_document_report *d)
{
    const litryn_authored_origin at =
        d->route_count ? d->route[0].whole : (litryn_authored_origin){.start = NO_OFFSET};
    char text[257];
    size_t length = d->runtime.diagnostic_length;
    if (length > sizeof(d->diagnostic))
    {
        length = sizeof(d->diagnostic);
    }
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = d->diagnostic[i];
        text[i] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
    }
    text[length] = 0;
    switch (d->outcome)
    {
        case LITRYN_DOCUMENT_UNKNOWN_COMMAND:
        {
            const size_t name =
                at.start == NO_OFFSET || at.source_entry ? 0 : command_name_length(j, at.start);
            report_in(j, at, "unknown command %.*s", (int)name,
                      name ? (const char *)j->input.data + at.start : "");
            return EXIT_LANGUAGE;
        }
        case LITRYN_DOCUMENT_SETUP:
            if (d->library[0])
            {
                /* Its offsets belong to that library's own bytes. */
                report_in(j, at, "library %s Lua setup refused: %s", d->library, text);
                break;
            }
            report_in(j, d->assembly.setup_origin, "Lua setup refused: %s", text);
            break;
        case LITRYN_DOCUMENT_CALL:
            report_in(j, at, "command evaluation refused: %s", text);
            break;
        case LITRYN_DOCUMENT_ASSEMBLY:
            if (d->has_origin)
            {
                report_in(j, d->origin, "%.*s", (int)d->runtime.diagnostic_length,
                          (const char *)d->diagnostic);
                break;
            }
            report_in(j,
                      d->assembly.outcome == LITRYN_ASSEMBLY_MULTIPLE_SETUP
                          ? d->assembly.second_setup_origin
                          : at,
                      "content assembly refused (outcome %d)", (int)d->assembly.outcome);
            break;
        case LITRYN_DOCUMENT_REALIZATION:
            if (d->has_origin)
            {
                report_in(j, d->origin, "%.*s", (int)d->runtime.diagnostic_length,
                          (const char *)d->diagnostic);
                break;
            }
            report_in(j, at, "content refused (outcome %d, typography %d, quantity %d)",
                      (int)d->realization.outcome, (int)d->realization.typography_outcome,
                      (int)d->realization.quantity_outcome);
            break;
        case LITRYN_DOCUMENT_LIMIT:
            report_in(j, at, "evaluation exhausted its %s limit", document_limit_name(d->limit));
            return EXIT_WORK;
        case LITRYN_DOCUMENT_COMPOSITION:
            report_in(j, d->composition.origin, "composition configuration refused (outcome %d)",
                      (int)d->composition.outcome);
            break;
        case LITRYN_DOCUMENT_CONTEXT:
        case LITRYN_DOCUMENT_EVALUATED:
        default:
            report_in(j, at, "document configuration refused");
            break;
    }
    report_lowering(j);
    return d->limit != LITRYN_DOCUMENT_LIMIT_NONE ? EXIT_WORK : EXIT_LANGUAGE;
}

static size_t story_offset(const job *j, size_t story)
{
    litryn_publishing_view view;
    return j->declared && litryn_publishing_get(j->declared, &view) == LITRYN_OK &&
                   story < view.source_story_count
               ? view.stories[story].whole.start
               : NO_OFFSET;
}

static int search_refusal(job *j, unsigned exhausted)
{
    static const char *const kinds[] = {"candidate", "state", "edge", "materialization"};
    report_at(j, NO_OFFSET, "paragraph search exhausted its %s budget",
              exhausted >= 1 && exhausted <= 4 ? kinds[exhausted - 1] : "work");
    return EXIT_WORK;
}

/* Classifies a refusal of the shared route. The report names the stage reached. */
static int route_refusal(job *j, litryn_result r)
{
    const litryn_publication_compile_report *c = &j->report;
    if (c->stage == LITRYN_PUBLICATION_COMPILE_GRAPH && c->graph == LITRYN_PUBLISHING_DEPENDENCY)
    {
        return dependency_refusal(j, &c->dependency, c->origin);
    }
    if (c->stage == LITRYN_PUBLICATION_COMPILE_GRAPH && c->graph != LITRYN_PUBLISHING_READY)
    {
        const char *hint = litryn_publishing_hint_message(c->hint);
        report_in(j, c->origin, "%s", hint ? hint : graph_refusal(c->graph));
        report_lowering(j);
        return graph_exit(c->graph);
    }
    if (c->flow.evaluation_refused)
    {
        return document_refusal(j, &c->flow.document);
    }
    const bool produced = c->stage >= LITRYN_PUBLICATION_COMPILE_PRODUCE;
    if (produced && c->produced.document.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        return document_refusal(j, &c->produced.document);
    }
    if (c->flow.unavailable_policy)
    {
        report_in(j, c->flow.policy_origin,
                  "the selected composition is unavailable in this build");
        return EXIT_LANGUAGE;
    }
    if (c->flow.outcome == LITRYN_NATIVE_FLOW_SEARCH)
    {
        return search_refusal(j, c->flow.search_exhausted);
    }
    if (produced && c->produced.search_exhausted)
    {
        return search_refusal(j, c->produced.search_exhausted);
    }
    if (j->memory.limited || r == LITRYN_ERROR_LIMIT)
    {
        return operational(j, "composition", LITRYN_ERROR_LIMIT);
    }
    if (r == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        return operational(j, "composition", r);
    }
    const litryn_native_report *native =
        c->flow.layout_refused ? &c->flow.layout : &c->produced.native;
    const size_t story = story_offset(j, c->produced.story);
    if (native->layout.unavailable_policy)
    {
        report_in(j, native->has_origin ? native->origin : (litryn_authored_origin){.start = story},
                  "the selected composition is unavailable in this build");
        return EXIT_LANGUAGE;
    }
    if (native->layout.shaping.outcome == LITRYN_TYPESETTING_FONT_UNAVAILABLE)
    {
        report_in(j, native->has_origin ? native->origin : (litryn_authored_origin){.start = story},
                  "missing font: the text needs a family or face this document does not provide; "
                  "declare it with \\font");
        return EXIT_DEPENDENCY;
    }
    if (produced && native->phase == LITRYN_NATIVE_INSPECTION &&
        native->hint == LITRYN_PUBLISHING_HINT_NONE)
    {
        report_at(j, story, "the publication scene could not be assembled");
        return EXIT_GEOMETRY;
    }
    if (native->hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        report_in(j, native->has_origin ? native->origin : (litryn_authored_origin){.start = story},
                  "%s", litryn_publishing_hint_message(native->hint));
        return EXIT_LANGUAGE;
    }
    report_in(j, native->has_origin ? native->origin : (litryn_authored_origin){.start = story},
              "typography refused the text (layout phase %d, shaping %d, composition %d)",
              (int)native->layout.phase, (int)native->layout.shaping.outcome,
              (int)native->layout.composition.outcome);
    return EXIT_LANGUAGE;
}

static int compose(job *j)
{
    j->policy = litryn_preview_policy(j->source, j->authored);
    j->policy.baseline.font_family = LITRYN_PUBLICATION_BASELINE_FAMILY;
    j->policy.baseline.font_family_length = strlen(LITRYN_PUBLICATION_BASELINE_FAMILY);
    const litryn_publication_compile_request q = {
        .document = j->policy,
        .syntax = j->syntax,
        .publication = 1,
        .fonts = j->fonts,
        .projection = litryn_publication_projection_limits(),
        .storage_bytes = LITRYN_PUBLICATION_STORAGE_BYTES,
#if LITRYN_NATIVE_RASTER
        .resources = j->resource_count ? j->resources : NULL,
#endif
        .resource_count = j->resource_count,
        .libraries = j->libraries};
    const litryn_result r = litryn_publication_compile(j->allocator, &q, &j->compiled, &j->report);
    if (r != LITRYN_OK)
    {
        return route_refusal(j, r);
    }
    /* A frame grown past its page's bleed is known once its text is measured: the published
     * graph says it, where the declared graph (said above) held a provisional box. */
    litryn_publishing_view view;
    if (j->compiled.graph && litryn_publishing_get(j->compiled.graph, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.warning_count; ++i)
        {
            if (view.warnings[i].kind == LITRYN_PUBLISHING_WARNING_FRAME_GROWN)
            {
                report_in(j, view.warnings[i].origin, "warning: %s",
                          litryn_publishing_warning_message(view.warnings[i].kind));
            }
        }
    }
    return EXIT_DONE;
}

/* What PDF/X-4 cannot take (litryn_native_scene_pdfx), each located where it has a place, and
 * what it writes with a warning, which never blocks. */
static int pdfx_check(job *j, const litryn_native_scene *scene)
{
    litryn_native_pdfx_problem problems[DIAGNOSTICS];
    litryn_native_pdfx_warning warnings[DIAGNOSTICS];
    size_t count = 0, warned = 0;
    if (litryn_native_scene_pdfx(scene, j->compiled.graph, j->allocator, problems, DIAGNOSTICS,
                                 &count, warnings, DIAGNOSTICS, &warned) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    for (size_t i = 0; i < count && i < DIAGNOSTICS; ++i)
    {
        report_in(j, problems[i].origin, "%s", litryn_publishing_hint_message(problems[i].hint));
    }
    for (size_t i = 0; i < warned && i < DIAGNOSTICS; ++i)
    {
        const uint32_t version = warnings[i].version;
        report_in(j, warnings[i].warning.origin, "warning: %s (ICC version %u.%u)",
                  litryn_publishing_warning_message(warnings[i].warning.kind),
                  (unsigned)(version >> 24), (unsigned)(version >> 20 & 0xFu));
    }
    return count ? EXIT_BLOCKED : EXIT_DONE;
}

/* When a PDF/X-4 file is made: SOURCE_DATE_EPOCH when set (reproducible builds), otherwise now. */
static bool pdfx_time(int64_t *out)
{
    const char *epoch = getenv("SOURCE_DATE_EPOCH");
    if (!epoch)
    {
        const time_t now = time(NULL);
        *out = now < 0 ? 0 : (int64_t)now;
        return now != (time_t)-1;
    }
    char *end = NULL;
    errno = 0;
    const long long seconds = strtoll(epoch, &end, 10);
    *out = seconds;
    return *epoch >= '0' && *epoch <= '9' && !*end && !errno && seconds <= 253402300799LL;
}

static int check(job *j)
{
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    const litryn_result r =
        litryn_publication_proof(scene, j->source, j->authored, j->compiled.graph, j->allocator,
                                 false, SIZE_MAX, 0, NULL, &j->preflight, NULL);
    if (r != LITRYN_OK)
    {
        return operational(j, "preflight", r);
    }
    j->preflighted = true;
    litryn_publishing_view view;
    if (litryn_publishing_get(j->compiled.graph, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    int status = EXIT_DONE;
    if (j->preflight.blocked)
    {
        status = EXIT_BLOCKED;
    }
    for (size_t i = 0; i < j->preflight.stories; ++i)
    {
        const unsigned f = j->preflight.flags[i] & ~(unsigned)LITRYN_NATIVE_PROOF_SEMANTIC;
        if (f)
        {
            report_in(j, view.stories[i].whole, "story %s blocks output:%s%s%s", view.stories[i].id,
                      f & LITRYN_NATIVE_PROOF_OVERSET ? " overset" : "",
                      f & LITRYN_NATIVE_PROOF_UNPLACED ? " unplaced" : "",
                      f & LITRYN_NATIVE_PROOF_OVERFULL ? " overfull" : "");
        }
    }
    const litryn_semantic_index *semantics = litryn_publication_semantics(&j->compiled);
    const litryn_semantic_issue *issues = semantics->issues.data;
    for (size_t i = 0; i < semantics->issues.length; ++i)
    {
        report_in(j, issues[i].origin,
                  issues[i].kind == LITRYN_SEMANTIC_DUPLICATE_LABEL ? "duplicate id %s"
                  : issues[i].kind == LITRYN_SEMANTIC_MISSING_TARGET
                      ? "no heading or figure has the id %s"
                  : issues[i].kind == LITRYN_SEMANTIC_NON_PRINTING_TARGET
                      ? "the id %s is on a non-printing layer: output has nothing there to refer to"
                  : issues[i].kind == LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED
                      ? "no \\endnotes after this endnote in its text collects it%s"
                      : "list nesting is deeper than eight levels%s",
                  issues[i].label);
    }
    /* `hyphenate` on where the text's language has no patterns: that text is not hyphenated,
     * which a warning says (LANGUAGE_12 §6, "Hyphenation"; it never blocks output). */
    const size_t unhyphenated = j->report.produced.native.layout.unavailable_language_spans;
    if (unhyphenated)
    {
        report_at(j, NO_OFFSET,
                  "warning: hyphenate is on, but %zu run%s of text %s in a language with no "
                  "hyphenation patterns, not hyphenated",
                  unhyphenated, unhyphenated == 1 ? "" : "s", unhyphenated == 1 ? "is" : "are");
    }
    /* A picture placed past what its pixels print sharply (LANGUAGE_12 §12): never blocks. */
    size_t low = 0;
    if (litryn_publication_resolution_warnings(scene, j->compiled.graph, j->allocator, NULL, NULL,
                                               NULL, 0, &low) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    if (low)
    {
        const size_t n = low;
        litryn_publishing_warning *warnings = NULL;
        uint32_t *ppi = NULL;
        char (*paths)[LITRYN_PUBLISHING_PATH_BYTES] = NULL;
        if (n > SIZE_MAX / sizeof(*paths) ||
            litryn_allocate(j->allocator, n * sizeof(*warnings),
                            _Alignof(litryn_publishing_warning), (void **)&warnings) != LITRYN_OK ||
            litryn_allocate(j->allocator, n * sizeof(*ppi), _Alignof(uint32_t), (void **)&ppi) !=
                LITRYN_OK ||
            litryn_allocate(j->allocator, n * sizeof(*paths), 1, (void **)&paths) != LITRYN_OK ||
            litryn_publication_resolution_warnings(scene, j->compiled.graph, j->allocator, warnings,
                                                   ppi, paths, n, &low) != LITRYN_OK)
        {
            status = EXIT_OPERATIONAL;
            low = 0;
        }
        for (size_t i = 0; i < low && i < n; ++i)
        {
            const char *message = litryn_publishing_warning_message(warnings[i].kind);
            if (warnings[i].origin.length)
            {
                report_in(j, warnings[i].origin, "warning: %s (%s, %u ppi)", message, paths[i],
                          (unsigned)ppi[i]);
            }
            else
            {
                report_at(j, NO_OFFSET, "warning: %s (a figure's %s, %u ppi)", message, paths[i],
                          (unsigned)ppi[i]);
            }
        }
        litryn_deallocate(j->allocator, warnings, warnings ? n * sizeof(*warnings) : 0,
                          _Alignof(litryn_publishing_warning));
        litryn_deallocate(j->allocator, ppi, ppi ? n * sizeof(*ppi) : 0, _Alignof(uint32_t));
        litryn_deallocate(j->allocator, paths, paths ? n * sizeof(*paths) : 0, 1);
    }
    if (j->o.pdf_standard)
    {
        const int refused = pdfx_check(j, scene);
        status = status == EXIT_DONE ? refused : status;
    }
    if (j->report.continuing && j->report.flow.outcome == LITRYN_NATIVE_FLOW_LIMIT)
    {
        report_at(
            j, NO_OFFSET,
            "the flow reached the most pages a page number can count with text still overset");
        status = EXIT_WORK;
    }
    return status;
}

static int write_output(job *j)
{
    /* Facts report zero pages truthfully; a paged format has nothing to hold. */
    if (j->o.format != FORMAT_FACTS && !j->preflight.pages)
    {
        report_at(j, NO_OFFSET,
                  "no pages: this document places nothing, so there is no %s to write; declare a "
                  "\\page or a \\paginate",
                  format_names[j->o.format]);
        return EXIT_NO_PAGES;
    }
    if (j->o.format == FORMAT_SVG && j->preflight.pages != 1)
    {
        report_at(j, NO_OFFSET,
                  "svg output holds one page and this document has %zu; use --format pdf",
                  j->preflight.pages);
        return EXIT_USAGE;
    }
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    litryn_vector bytes = {0};
    litryn_native_preflight checked = {0};
    litryn_publication_pdfx pdfx = {0};
    if (j->o.pdf_standard && !pdfx_time(&pdfx.time))
    {
        report_at(j, NO_OFFSET, "SOURCE_DATE_EPOCH is not a whole number of seconds up to 9999");
        return EXIT_USAGE;
    }
    const litryn_result r =
        j->o.format == FORMAT_FACTS
            ? litryn_native_scene_facts(scene, j->source, j->authored, j->compiled.graph,
                                        j->allocator, SIZE_MAX, &bytes)
            : litryn_publication_proof(scene, j->source, j->authored, j->compiled.graph,
                                       j->allocator, j->o.format == FORMAT_PDF,
                                       j->o.format == FORMAT_PDF ? SIZE_MAX : 0, SIZE_MAX,
                                       j->o.pdf_standard ? &pdfx : NULL, &checked, &bytes);
    litryn_native_preflight_release(&checked);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return operational(j, "output", r);
    }
    int status = EXIT_DONE;
    if (litryn_resource_digest(bytes.data, bytes.length, j->output_digest) != LITRYN_OK ||
        !litryn_host_publish(j->o.output, &j->input_stat, &bytes))
    {
        report_at(j, NO_OFFSET, "cannot write %s: %s", j->o.output, strerror(errno));
        status = EXIT_OPERATIONAL;
    }
    else
    {
        j->wrote = true;
        j->output_bytes = bytes.length;
    }
    litryn_vector_destroy(&bytes);
    return status;
}

static void hex(const unsigned char digest[32], char out[65])
{
    for (size_t i = 0; i < 32; ++i)
    {
        (void)snprintf(out + 2 * i, 3, "%02x", digest[i]);
    }
}

static const char providers_identity[] =
    "raster=" PROVIDER_FLAG(LITRYN_NATIVE_RASTER) ",liang=" PROVIDER_FLAG(
        LITRYN_TEXT_LIANG) ",optimizer=" PROVIDER_FLAG(LITRYN_TEXT_OPTIMIZER);

/* Hash of a host-assembled text: one digest per identity, never a reported fragment. */
static bool identity_digest(job *j, litryn_vector *text, char out[65])
{
    unsigned char digest[32];
    const bool ok = litryn_resource_digest(text->data, text->length, digest) == LITRYN_OK;
    litryn_vector_destroy(text);
    if (ok)
    {
        hex(digest, out);
    }
    (void)j;
    return ok;
}

/* Fonts as loaded, declared image digests in digest order of arrival, and the providers
 * this build selected. Hyphenation data is pinned through the build's input digest. */
static bool resources_digest(job *j)
{
    litryn_vector text = {0};
    bool ok = litryn_vector_init(&text, j->allocator, 1, 1) == LITRYN_OK;
    for (size_t i = 0; ok && i < j->font_digest_count; ++i)
    {
        ok = litryn_vector_append(&text, j->font_digests[i], 32) == LITRYN_OK;
    }
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; ok && i < j->resource_count; ++i)
    {
        ok = litryn_vector_append(&text, litryn_raster_image_view(j->resources[i]).digest, 32) ==
             LITRYN_OK;
    }
#endif
    ok = ok &&
         litryn_vector_append(&text, providers_identity, sizeof(providers_identity)) == LITRYN_OK;
    if (!ok)
    {
        litryn_vector_destroy(&text);
        return false;
    }
    return identity_digest(j, &text, j->resources_identity);
}

static bool build_digest(job *j)
{
    static const char inputs[] = LITRYN_BUILD_INPUTS;
#ifdef __VERSION__
    static const char compiler[] = __VERSION__;
#else
    static const char compiler[] = "unknown";
#endif
    litryn_vector text = {0};
    const bool ok = litryn_vector_init(&text, j->allocator, 1, 1) == LITRYN_OK &&
                    litryn_vector_append(&text, inputs, sizeof(inputs)) == LITRYN_OK &&
                    litryn_vector_append(&text, compiler, sizeof(compiler)) == LITRYN_OK;
    if (!ok)
    {
        litryn_vector_destroy(&text);
        return false;
    }
    return identity_digest(j, &text, j->build_identity);
}

/* A chosen release (LANGUAGE_12 §7): the default family and maths face it composes with are its
 * own bytes, so the same source and release give the same pages on every machine. A document's
 * declared faces are its own resources, never the release's. */
static int release_gate(job *j)
{
    const litryn_release *release = litryn_release_named(j->o.release);
    if (!release || !j->fonts_hashed)
    {
        return EXIT_DONE;
    }
    char digest[65];
    for (size_t i = 0; j->default_family && i < 4; ++i)
    {
        hex(j->font_digests[i], digest);
        if (strcmp(digest, release->family[i].sha256))
        {
            report_at(j, NO_OFFSET,
                      "%s differs from release %s's: sha256 %s, the release's %s; pass its file "
                      "or choose the release these bytes belong to",
                      release->family[i].name, release->name, digest, release->family[i].sha256);
            return EXIT_DEPENDENCY;
        }
    }
    if (j->math_digest != SIZE_MAX)
    {
        hex(j->font_digests[j->math_digest], digest);
        if (strcmp(digest, release->math.sha256))
        {
            report_at(j, NO_OFFSET,
                      "the maths face %s differs from release %s's: sha256 %s, the release's %s",
                      j->o.math_font, release->name, digest, release->math.sha256);
            return EXIT_DEPENDENCY;
        }
    }
    return EXIT_DONE;
}

/* An unsupported language refuses before any layout; the bytes stay exactly as they
 * are and nothing is rewritten. */
static int language_gate(job *j)
{
    if (!j->o.expect_language)
    {
        return EXIT_DONE;
    }
    const unsigned stated = (unsigned)strtoul(j->o.expect_language, NULL, 10);
    if (stated >= LITRYN_LANGUAGE_MINIMUM && stated <= LITRYN_LANGUAGE_VERSION)
    {
        return EXIT_DONE;
    }
    report_at(j, NO_OFFSET,
              "source language version %u is not supported by this build (it reads %u to %u); "
              "%s is unchanged and readable as text, and nothing was migrated",
              stated, LITRYN_LANGUAGE_MINIMUM, LITRYN_LANGUAGE_VERSION, j->o.input);
    return EXIT_LANGUAGE;
}

/* Layout, resources and build: a warning unless exact proof reproduction was asked. */
static int identity_gate(job *j)
{
    if (!resources_digest(j) || !build_digest(j))
    {
        return operational(j, "identity", LITRYN_ERROR_OUT_OF_MEMORY);
    }
    const litryn_compatibility_identity current = {LITRYN_LANGUAGE_VERSION, LITRYN_LAYOUT_PROFILE,
                                                   j->resources_identity, j->build_identity};
    const litryn_compatibility_identity stated = {
        j->o.expect_language ? (unsigned)strtoul(j->o.expect_language, NULL, 10) : 0,
        j->o.expect_layout, j->o.expect_resources, j->o.expect_build};
    j->compatibility =
        litryn_compatibility_check(&current, &stated, LITRYN_LANGUAGE_MINIMUM, j->o.require_exact);
    j->compatibility_checked = true;
    static const char *const names[] = {"layout profile", "pinned resources", "build"};
    const litryn_compatibility_state states[] = {
        j->compatibility.layout, j->compatibility.resources, j->compatibility.build};
    const char *const had[] = {j->o.expect_layout, j->o.expect_resources, j->o.expect_build};
    const char *const now[] = {current.layout, current.resources, current.build};
    for (size_t i = 0; i < 3; ++i)
    {
        if (states[i] == LITRYN_COMPATIBILITY_MISMATCH)
        {
            report_at(j, NO_OFFSET, "%s: %s differs: stated %s, this run %s%s",
                      j->o.require_exact ? "refused" : "warning", names[i], had[i], now[i],
                      j->o.require_exact ? "; exact proof reproduction was required"
                                         : "; the source is accepted but output may differ");
        }
    }
    return j->compatibility.refused ? EXIT_DEPENDENCY : EXIT_DONE;
}

/* What composition recorded, and which records supplied each story's values. */
static const char *explanation_kind(const litryn_native_explanation *e)
{
    static const char *const keeps[] = {"", "keep-with-next", "orphans", "widows"};
    static const char *const transitions[] = {"",          "next-column",    "next-frame",
                                              "next-page", "next-left-page", "next-right-page"};
    static const char *const oversets[] = {"region-ran-out", "line-taller-than-region",
                                           "flow-limit", "search-exhausted"};
    return e->kind == LITRYN_NATIVE_EXPLAIN_KEEP           ? keeps[e->reason]
           : e->kind == LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE ? transitions[e->reason]
           : e->kind == LITRYN_NATIVE_EXPLAIN_OVERSET      ? oversets[e->reason]
                                                           : "region-full";
}

static int explain(job *j)
{
    const litryn_native_scene *scene = litryn_native_publication_scene(j->compiled.publication);
    litryn_result r =
        litryn_vector_init(&j->explanations, j->allocator, sizeof(litryn_native_explanation),
                           _Alignof(litryn_native_explanation));
    if (r == LITRYN_OK)
    {
        r = litryn_native_scene_explain(scene, j->source, j->authored, j->compiled.graph,
                                        (unsigned)j->report.flow.outcome, j->report.flow.failed,
                                        &j->explanations);
    }
    if (r != LITRYN_OK)
    {
        return operational(j, "explanation", r);
    }
    if (j->o.json)
    {
        return EXIT_DONE;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(j->compiled.graph, &view) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    const litryn_native_explanation *list = j->explanations.data;
    for (size_t i = 0; i < j->explanations.length; ++i)
    {
        const litryn_native_explanation *e = &list[i];
        size_t line;
        size_t column;
        locate(j, e->source, &line, &column);
        printf("%s:%zu:%zu: story %s", j->o.input, line, column, view.stories[e->story].id);
        if (e->page != SIZE_MAX)
        {
            printf(" page %zu", e->page + 1);
        }
        switch (e->kind)
        {
            case LITRYN_NATIVE_EXPLAIN_KEEP:
                printf(": moved by %s", explanation_kind(e));
                if (e->minimum)
                {
                    printf(" (at least %u lines)", e->minimum);
                }
                break;
            case LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE:
                printf(": break-before %s", explanation_kind(e));
                break;
            case LITRYN_NATIVE_EXPLAIN_REGION_FULL:
                printf(": the previous region had no room for this line");
                break;
            default:
                printf(": overset, %s", explanation_kind(e));
                break;
        }
        if (e->cause_length)
        {
            locate(j, e->cause_source, &line, &column);
            printf(", constrained by the paragraph at %zu:%zu", line, column);
        }
        putchar('\n');
    }
    /* Composition suppliers by scope: each story, then each declared paragraph style. */
    static const char *const scopes[] = {"engine", "document", "story style", "named style",
                                         "local"};
    for (size_t s = 0; s < view.story_count + view.style_count; ++s)
    {
        const bool story = s < view.story_count;
        if (story && view.stories[s].instance)
        {
            continue;
        }
        const char *named = story ? NULL : view.styles[s - view.story_count].id;
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution resolved;
        litryn_composition_chain chain;
        r = litryn_composition_resolve_chain(j->allocator, j->source, view.source_id, j->authored,
                                             &budget, j->compiled.graph, story ? s : 0, named,
                                             litryn_authored_handle_null(), &resolved, &chain);
        if (r != LITRYN_OK || resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            continue;
        }
        for (size_t f = 0; f < LITRYN_COMPOSITION_FIELD_COUNT; ++f)
        {
            for (size_t scope = 5; chain.present[f] && scope-- > 0;)
            {
                if (chain.present[f] & (1u << scope))
                {
                    size_t line;
                    size_t column;
                    char label[48];
                    litryn_composition_field_label((litryn_composition_field)f, label);
                    locate(j, chain.origins[f][scope].start, &line, &column);
                    printf("%s:%zu:%zu: %s %s: %s from %s\n", j->o.input, line, column,
                           story ? "story" : "style", story ? view.stories[s].id : named, label,
                           scopes[scope]);
                }
            }
        }
    }
    return EXIT_DONE;
}

static int run(job *j)
{
    if (litryn_library_bank_create(j->allocator, &j->libraries) != LITRYN_OK)
    {
        return EXIT_OPERATIONAL;
    }
    int status = read_input(j);
    if (status == EXIT_DONE)
    {
        status = language_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = frontend(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_libraries(j);
    }
    if (status == EXIT_DONE)
    {
        status = trust_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_fonts(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_math_font(j);
    }
    if (status == EXIT_DONE)
    {
        status = release_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = load_resources(j);
    }
    if (status == EXIT_DONE)
    {
        status = graph_declared(j);
    }
    if (status == EXIT_DONE)
    {
        status = identity_gate(j);
    }
    if (status == EXIT_DONE)
    {
        status = compose(j);
    }
    if (status == EXIT_DONE)
    {
        status = check(j);
    }
    if (j->o.explain && j->compiled.publication)
    {
        const int explained = explain(j);
        status = status == EXIT_DONE ? explained : status;
    }
    if (status == EXIT_DONE && !j->o.check)
    {
        status = write_output(j);
    }
    return status;
}

static void json_string(const char *s)
{
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; p && *p; ++p)
    {
        if (*p == '"' || *p == '\\')
        {
            printf("\\%c", *p);
        }
        else if (*p < 0x20 || *p >= 0x7f)
        {
            printf("\\u%04x", (unsigned)*p);
        }
        else
        {
            putchar(*p);
        }
    }
    putchar('"');
}

static double points(const litryn_quantity_length *length)
{
    return (double)length->absolute.numerator * 72.0 / (double)length->absolute.denominator;
}

/* What actually governed this run: host baseline, and what source settings chose. */
typedef struct effective
{
    double baseline_pt, page_width_pt, page_height_pt;
    bool page_known, line_composer;
    const char *language;
    size_t language_length;
} effective;

static effective effective_profile(const job *j)
{
    const litryn_document_request policy = litryn_preview_policy(NULL, NULL);
    effective e = {.baseline_pt = points(&policy.baseline.font_size),
                   .language = policy.baseline.language,
                   .language_length = policy.baseline.language_length};
    litryn_publishing_view view;
    const litryn_publishing *graph = j->compiled.graph ? j->compiled.graph : j->declared;
    if (graph && litryn_publishing_get(graph, &view) == LITRYN_OK && view.page_count)
    {
        e.page_known = true;
        e.page_width_pt = points(&view.pages[0].width);
        e.page_height_pt = points(&view.pages[0].height);
        /* A document-wide report: true only when every story agrees, none speaks for all. */
        e.line_composer = view.source_story_count != 0;
        for (size_t i = 0; i < view.source_story_count; ++i)
        {
            e.line_composer = e.line_composer && view.stories[i].line_oriented;
        }
    }
    return e;
}

static void summarize(const job *j, int status)
{
    const effective e = effective_profile(j);
    fprintf(stderr, "litryn compile: exit=%d family=%s baseline=%gpt language=%.*s evaluate=%s",
            status, LITRYN_PUBLICATION_BASELINE_FAMILY, e.baseline_pt, (int)e.language_length,
            e.language, j->o.evaluate ? "on" : "off");
    if (e.page_known)
    {
        fprintf(stderr, " page=%gx%gpt composer=%s", e.page_width_pt, e.page_height_pt,
                e.line_composer ? "line" : "paragraph");
    }
    if (j->preflighted)
    {
        fprintf(stderr, " pages=%zu stories=%zu blocked=%zu", j->preflight.pages,
                j->preflight.stories, j->preflight.blocked);
    }
    if (j->report.page_passes > 1)
    {
        /* Page references settled after more than one composition (LANGUAGE_12 §12). */
        fprintf(stderr, " page-passes=%u", j->report.page_passes);
    }
    if (j->wrote)
    {
        fprintf(stderr, " format=%s bytes=%zu", format_names[j->o.format], j->output_bytes);
    }
    fputc('\n', stderr);
    if (!j->o.json)
    {
        return;
    }
    char digest[65];
    printf("{\"exit\":%d,\"input\":", status);
    json_string(j->o.input);
    printf(",\"output\":");
    if (j->wrote)
    {
        json_string(j->o.output);
    }
    else
    {
        printf("null");
    }
    printf(",\"format\":\"%s\",\"check\":%s", format_names[j->o.format],
           j->o.check ? "true" : "false");
    if (j->o.pdf_standard)
    {
        printf(",\"pdfStandard\":\"x4\"");
    }
    printf(",\"profile\":{\"family\":");
    json_string(LITRYN_PUBLICATION_BASELINE_FAMILY);
    printf(",\"fontDir\":");
    json_string(j->o.font_dir);
    printf(",\"baselinePt\":%g,\"language\":\"%.*s\",\"evaluate\":%s", e.baseline_pt,
           (int)e.language_length, e.language, j->o.evaluate ? "true" : "false");
    if (e.page_known)
    {
        printf(",\"pageWidthPt\":%g,\"pageHeightPt\":%g,\"composer\":\"%s\"", e.page_width_pt,
               e.page_height_pt, e.line_composer ? "line" : "paragraph");
    }
    printf("}");
    if (j->preflighted)
    {
        printf(",\"pages\":%zu,\"stories\":%zu,\"blocked\":%zu", j->preflight.pages,
               j->preflight.stories, j->preflight.blocked);
    }
    if (j->source_hashed)
    {
        hex(j->source_digest, digest);
        printf(",\"sourceSha256\":\"%s\"", digest);
    }
    litryn_publishing_view used = {0};
    if (j->declared && litryn_publishing_get(j->declared, &used) == LITRYN_OK && used.use_count)
    {
        printf(",\"libraries\":[");
        for (size_t i = 0; i < used.use_count; ++i)
        {
            hex(used.uses[i].digest, digest);
            printf("%s{\"library\":", i ? "," : "");
            json_string(used.uses[i].library);
            printf(",\"path\":");
            json_string(used.uses[i].path);
            printf(",\"sha256\":\"%s\",\"pinned\":%s}", digest,
                   used.uses[i].pinned ? "true" : "false");
        }
        printf("]");
    }
    if (j->wrote)
    {
        hex(j->output_digest, digest);
        printf(",\"outputBytes\":%zu,\"outputSha256\":\"%s\"", j->output_bytes, digest);
    }
    /* The four identities, and how a stated expectation compared. */
    static const char *const states[] = {"unstated", "match", "mismatch"};
    printf(",\"identities\":{\"language\":{\"version\":%u,\"minimum\":%u},"
           "\"layout\":{\"profile\":\"%s\"},\"resources\":{\"sha256\":\"%s\","
           "\"providers\":\"%s\",\"fonts\":[",
           LITRYN_LANGUAGE_VERSION, LITRYN_LANGUAGE_MINIMUM, LITRYN_LAYOUT_PROFILE,
           j->resources_identity, providers_identity);
    for (size_t i = 0; j->fonts_hashed && i < j->font_digest_count; ++i)
    {
        hex(j->font_digests[i], digest);
        printf("%s\"%s\"", i ? "," : "", digest);
    }
    printf("]},\"build\":{\"sha256\":\"%s\",\"inputs\":\"%s\"}", j->build_identity,
           LITRYN_BUILD_INPUTS);
    /* The release whose data composed, and whether it was chosen or the build's default. */
    const litryn_release *release =
        j->o.release ? litryn_release_named(j->o.release) : litryn_release_current();
    printf(",\"release\":{\"name\":\"%s\",\"chosen\":%s,\"hyphenation\":\"%s\","
           "\"shaping\":\"%s\",\"lineBreaking\":\"%s\",\"unicode\":\"%s\",\"family\":[",
           release->name, j->o.release ? "true" : "false", release->hyphenation, release->shaping,
           release->line_breaking, release->unicode);
    for (size_t i = 0; i < 4; ++i)
    {
        printf("%s{\"file\":\"%s\",\"sha256\":\"%s\"}", i ? "," : "", release->family[i].name,
               release->family[i].sha256);
    }
    printf("],\"math\":{\"file\":\"%s\",\"sha256\":\"%s\"}}}", release->math.name,
           release->math.sha256);
    printf(",\"compatibility\":{\"checked\":%s,\"languageSupported\":%s,\"layout\":\"%s\","
           "\"resources\":\"%s\",\"build\":\"%s\",\"exactProofRequired\":%s,\"refused\":%s}",
           j->compatibility_checked ? "true" : "false",
           !j->compatibility_checked || j->compatibility.language_supported ? "true" : "false",
           states[j->compatibility.layout], states[j->compatibility.resources],
           states[j->compatibility.build], j->o.require_exact ? "true" : "false",
           j->compatibility.refused ? "true" : "false");
    if (j->o.explain)
    {
        printf(",\"explanations\":[");
        const litryn_native_explanation *list = j->explanations.data;
        static const char *const kinds[] = {"keep", "break-before", "region-full", "overset"};
        for (size_t i = 0; i < j->explanations.length; ++i)
        {
            size_t line;
            size_t column;
            locate(j, list[i].source, &line, &column);
            printf("%s{\"kind\":\"%s\",\"reason\":\"%s\",\"line\":%zu,\"column\":%zu", i ? "," : "",
                   kinds[list[i].kind], explanation_kind(&list[i]), line, column);
            if (list[i].page != SIZE_MAX)
            {
                printf(",\"page\":%zu", list[i].page + 1);
            }
            printf("}");
        }
        printf("]");
    }
    printf(",\"diagnostics\":[");
    for (size_t i = 0; i < j->diagnostic_count; ++i)
    {
        const diagnostic *d = &j->diagnostics[i];
        printf("%s{", i ? "," : "");
        if (d->file[0])
        {
            printf("\"file\":");
            json_string(d->file);
            putchar(',');
        }
        if (d->line)
        {
            printf("\"line\":%zu,\"column\":%zu,", d->line, d->column);
        }
        printf("\"message\":");
        json_string(d->message);
        printf("}");
    }
    printf("]}\n");
}

/* Room for `count` face digests, replacing any before. */
static bool font_digests_reserve(job *j, size_t count)
{
    if (j->font_digests)
    {
        litryn_deallocate(j->allocator, j->font_digests, j->font_digest_count * 32, 1);
        j->font_digests = NULL;
    }
    j->font_digest_count = 0;
    if (!count)
    {
        return true;
    }
    if (count > SIZE_MAX / 32 ||
        litryn_allocate(j->allocator, count * 32, 1, (void **)&j->font_digests) != LITRYN_OK)
    {
        return false;
    }
    j->font_digest_count = count;
    return true;
}

static void cleanup(job *j)
{
    font_digests_reserve(j, 0);
    litryn_native_preflight_release(&j->preflight);
    litryn_publication_compile_report_release(&j->report);
    litryn_vector_destroy(&j->explanations);
    litryn_publication_compiled_destroy(&j->compiled);
    litryn_publishing_destroy(j->declared);
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; i < j->resource_count; ++i)
    {
        litryn_raster_image_destroy(j->resources[i]);
    }
    if (j->resources)
    {
        litryn_deallocate(j->allocator, j->resources, j->resource_capacity * sizeof(*j->resources),
                          _Alignof(litryn_raster_image *));
    }
#endif
    litryn_font_opentype_destroy(j->fonts);
    litryn_library_book_destroy(&j->book); /* Owns the composed result j->authored may name. */
    litryn_authored_result_destroy(j->lowered);
    litryn_syntax_tree_destroy(j->syntax);
    litryn_token_stream_destroy(j->tokens);
    litryn_source_destroy(j->source);
    litryn_vector_destroy(&j->input);
    litryn_library_bank_destroy(j->libraries);
    litryn_project_destroy(&j->project);
}

int litryn_compile_command(int argc, char **argv)
{
    /* Too large for the stack alongside the producer's own frames. */
    job *j = NULL;
    if (litryn_allocate(litryn_allocator_system(), sizeof(*j), _Alignof(job), (void **)&j) !=
        LITRYN_OK)
    {
        fputs("litryn compile: out of memory\n", stderr);
        return EXIT_OPERATIONAL;
    }
    *j = (job){.math_digest = SIZE_MAX};
    int status = parse(argc, argv, &j->o);
    if (status < 0)
    {
        j->allocator = (litryn_allocator){&j->memory, allocate, release};
        status = run(j);
        summarize(j, status);
        cleanup(j);
        if (j->memory.live)
        {
            fputs("litryn compile: allocation imbalance\n", stderr);
            status = EXIT_OPERATIONAL;
        }
    }
    litryn_deallocate(litryn_allocator_system(), j, sizeof(*j), _Alignof(job));
    return status;
}
